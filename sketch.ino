/*
 * Armario inteligente — Internet de las Cosas
 * Gabriela Sacher · simulación Wokwi (ESP32 DevKit V1)
 *
 * El ESP32 no elige la prenda. Publica un evento JSON y espera
 * el comando que arma n8n (planilla Config_Base + Open-Meteo).
 * Al llegar el comando enciende un solo LED y muestra en el LCD
 * la prenda y el nombre de la lista (sin tildes).
 *
 * Publica:  curso/comision/gabriela/eventos
 * Escucha:  curso/comision/gabriela/comandos
 * Broker:   broker.hivemq.com  puerto 1883 (TCP)
 *
 * Controles (igual que antes):
 *  - Pulsación corta: consulta el clima, o en demo alterna la lluvia.
 *  - Pulsación larga (~1,5 s): entra o sale del modo demo.
 *  - Potenciómetro (solo demo): temperatura simulada de 0 a 40 °C.
 *
 * FALLBACK DE LA DEFENSA: si no hay WiFi, el broker no responde o
 * n8n no manda el comando a tiempo, el ESP32 aplica las mismas
 * reglas en el dispositivo para que la demo siga. El LCD dice
 * "Local sin n8n". En condiciones normales se prefiere publicar
 * el evento y esperar el comando.
 */

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ----------------- WiFi y MQTT -----------------
static const char* WIFI_SSID = "Wokwi-GUEST";
static const char* WIFI_PASS = "";
static const int WIFI_CHANNEL = 6;

static const char* MQTT_HOST = "broker.hivemq.com";
static const int MQTT_PORT = 1883;
static const char* MQTT_CLIENT_ID = "gabriela-armario-esp32";
static const char* TOPIC_EVENTOS = "curso/comision/gabriela/eventos";
static const char* TOPIC_COMANDOS = "curso/comision/gabriela/comandos";

static const unsigned long INTERVALO_CONSULTA_MS = 3UL * 60UL * 1000UL;
static const unsigned long ESPERA_COMANDO_MS = 15000;
static const unsigned long GRACIA_ARRANQUE_MS = 18000;
static const unsigned long REINTENTO_MQTT_MS = 8000;

// ----------------- Pines (no cambiar: coinciden con diagram.json) -----------------
static const int PIN_BOTON = 27;  // INPUT_PULLUP, presionado = LOW
static const int PIN_POT = 34;    // ADC1, solo entrada
static const int PIN_SDA = 21;
static const int PIN_SCL = 22;

struct Gancho {
    const char* id;
    const char* nombre;
    int gpio;
};

static const Gancho GANCHOS[] = {
    {"abrigo", "Abrigo pesado", 13},
    {"campera", "Campera", 14},
    {"liviana", "Capa liviana", 18},
    {"remera", "Remera", 19},
    {"impermeable", "Impermeable", 23}
};
static const int CANT_GANCHOS = 5;

LiquidCrystal_I2C lcd(0x27, 16, 2);
WiFiClient wifiCliente;
PubSubClient mqtt(wifiCliente);

// ----------------- Estado -----------------
bool modoDemo = false;
bool demoPorFallo = false;  // demo solo porque no llegó un comando
bool lluviaDemo = false;
bool esperandoComando = false;
bool consultaInicialPublicada = false;
bool hayDatoEnPantalla = false;
bool wifiAvisado = false;

float temperatura = 20.0f;
float potSuave = -1.0f;
float ultimaTempDemo = -999.0f;
int prendaActual = 2;

unsigned long inicioMs = 0;
unsigned long publicadoMs = 0;
unsigned long ultimaConsultaMs = 0;
unsigned long ultimoCambioPotMs = 0;
unsigned long ultimoPubPotMs = 0;
unsigned long ultimoIntentoWifiMs = 0;
unsigned long ultimoIntentoMqttMs = 0;
unsigned long ultimoIntentoInicioMs = 0;
bool arranqueResuelto = false;

static const unsigned long DEBOUNCE_MS = 40;
static const unsigned long LARGA_MS = 1500;
int ultimoEstadoBoton = HIGH;
int estadoBotonEstable = HIGH;
unsigned long ultimoCambioBotonMs = 0;
unsigned long inicioPulsacionMs = 0;
bool pulsacionLargaHecha = false;

char ultLinea1[17] = "";
char ultLinea2[17] = "";

// ----------------- LEDs y LCD -----------------
void apagarLeds() {
    for (int i = 0; i < CANT_GANCHOS; i++) {
        digitalWrite(GANCHOS[i].gpio, LOW);
    }
}

void encenderLed(int indice) {
    apagarLeds();
    if (indice >= 0 && indice < CANT_GANCHOS) {
        digitalWrite(GANCHOS[indice].gpio, HIGH);
    }
}

// El LCD 16x2 no dibuja UTF-8. Copiamos solo ASCII y sacamos tildes.
void textoLcd(char* dest, size_t capacidad, const char* src) {
    size_t j = 0;
    size_t maximo = (capacidad > 0) ? capacidad - 1 : 0;
    for (size_t i = 0; src && src[i] && j < maximo;) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 32 && c < 127) {
            dest[j++] = (char)c;
            i++;
            continue;
        }
        if (c == 0xC3 && src[i + 1]) {
            unsigned char d = (unsigned char)src[i + 1];
            char reemplazo = 0;
            if (d == 0xA1 || d == 0x81) reemplazo = 'a';
            else if (d == 0xA9 || d == 0x89) reemplazo = 'e';
            else if (d == 0xAD || d == 0x8D) reemplazo = 'i';
            else if (d == 0xB3 || d == 0x93) reemplazo = 'o';
            else if (d == 0xBA || d == 0x9A || d == 0xBC || d == 0x9C) reemplazo = 'u';
            else if (d == 0xB1) reemplazo = 'n';
            else if (d == 0x91) reemplazo = 'N';
            if (reemplazo && j < maximo) dest[j++] = reemplazo;
            i += 2;
            continue;
        }
        i++;
    }
    dest[j] = '\0';
}

void mostrarLineas(const char* linea1, const char* linea2) {
    char a[17];
    char b[17];
    textoLcd(a, sizeof(a), linea1);
    textoLcd(b, sizeof(b), linea2);
    if (strcmp(a, ultLinea1) == 0 && strcmp(b, ultLinea2) == 0) return;
    strncpy(ultLinea1, a, sizeof(ultLinea1) - 1);
    ultLinea1[sizeof(ultLinea1) - 1] = '\0';
    strncpy(ultLinea2, b, sizeof(ultLinea2) - 1);
    ultLinea2[sizeof(ultLinea2) - 1] = '\0';
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print(ultLinea1);
    lcd.setCursor(0, 1);
    lcd.print(ultLinea2);
}

void mostrarPrenda(const char* nombre, const char* segunda) {
    char limpio[17];
    char linea1[17];
    textoLcd(limpio, sizeof(limpio), nombre);
    if (modoDemo) snprintf(linea1, sizeof(linea1), "D %s", limpio);
    else snprintf(linea1, sizeof(linea1), "%s", limpio);
    mostrarLineas(linea1, segunda);
    hayDatoEnPantalla = true;
}

// ----------------- Reglas locales (solo fallback) -----------------
// Misma tabla que Config_Base: lluvia -> impermeable;
// <12 abrigo; 12 a <18 campera; 18 a <24 capa liviana; >=24 remera.
// No es la decisión del sistema: n8n lee la planilla y manda el comando.
int elegirPrendaLocal(float tempC, bool lluvia) {
    if (lluvia) return 4;
    if (tempC < 12.0f) return 0;
    if (tempC < 18.0f) return 1;
    if (tempC < 24.0f) return 2;
    return 3;
}

void aplicarFallbackLocal(const char* motivo) {
    esperandoComando = false;
    bool lluvia = modoDemo && lluviaDemo;
    prendaActual = elegirPrendaLocal(temperatura, lluvia);
    encenderLed(prendaActual);
    mostrarPrenda(GANCHOS[prendaActual].nombre, "Local sin n8n");

    Serial.print("Fallback local (");
    Serial.print(motivo);
    Serial.print("): ");
    Serial.print(temperatura, 1);
    Serial.print(" C, lluvia ");
    Serial.print(lluvia ? "SI" : "NO");
    Serial.print(" -> ");
    Serial.println(GANCHOS[prendaActual].nombre);
}

void alFallarRed(const char* motivo) {
    if (!modoDemo) {
        modoDemo = true;
        demoPorFallo = true;
        temperatura = leerTempPot();
        ultimaTempDemo = temperatura;
        ultimoPubPotMs = millis();
        Serial.print("Paso a DEMO (");
        Serial.print(motivo);
        Serial.println("). Pulsacion larga para reintentar la consulta.");
    }
    aplicarFallbackLocal(motivo);
}

// ----------------- Potenciómetro -----------------
float leerTempPot() {
    int crudo = analogRead(PIN_POT);
    if (crudo < 0) crudo = 0;
    if (crudo > 4095) crudo = 4095;
    float t = (crudo * 40.0f) / 4095.0f;
    if (potSuave < 0.0f) potSuave = t;
    else potSuave = potSuave * 0.7f + t * 0.3f;
    if (potSuave < 0.0f) potSuave = 0.0f;
    if (potSuave > 40.0f) potSuave = 40.0f;
    return potSuave;
}

// ----------------- MQTT: publicar evento -----------------
bool armarEvento(char* dest, size_t capacidad, const char* accion, const char* origen) {
#if ARDUINOJSON_VERSION_MAJOR >= 7
    JsonDocument doc;
#else
    StaticJsonDocument<384> doc;
#endif
    char tempTxt[16];
    snprintf(tempTxt, sizeof(tempTxt), "%.1f", temperatura);
    doc["alumno"] = "gabriela";
    doc["accion"] = accion;
    doc["origen"] = origen;
    doc["modo"] = modoDemo ? "demo" : "real";
    doc["temperatura"] = serialized(tempTxt);
    doc["lluvia"] = modoDemo ? lluviaDemo : false;
    size_t escrito = serializeJson(doc, dest, capacidad);
    return escrito > 0 && escrito < capacidad;
}

// fallbackSiFalla: en un pedido de la persona, si no hay broker
// se enciende el LED con las reglas locales. El intento automático
// del arranque no fuerza el demo: espera la gracia de 18 s.
bool publicarEvento(const char* accion, const char* origen, bool fallbackSiFalla) {
    char cuerpo[384];
    if (!armarEvento(cuerpo, sizeof(cuerpo), accion, origen)) {
        Serial.println("No pude armar el JSON del evento.");
        if (fallbackSiFalla) alFallarRed("json");
        return false;
    }

    Serial.print("Evento: ");
    Serial.println(cuerpo);

    if (WiFi.status() == WL_CONNECTED && mqtt.connected() &&
        mqtt.publish(TOPIC_EVENTOS, cuerpo)) {
        esperandoComando = true;
        publicadoMs = millis();
        ultimaConsultaMs = millis();
        consultaInicialPublicada = true;
        mostrarLineas("Esperando", "comando n8n...");
        return true;
    }

    Serial.println("No se publico el evento.");
    if (fallbackSiFalla) alFallarRed("sin MQTT");
    return false;
}

int indicePorComando(int gpio, const char* led, const char* prenda) {
    if (gpio > 0) {
        for (int i = 0; i < CANT_GANCHOS; i++) {
            if (GANCHOS[i].gpio == gpio) return i;
        }
    }
    const char* id = (led && led[0]) ? led : prenda;
    if (id && id[0]) {
        for (int i = 0; i < CANT_GANCHOS; i++) {
            if (strcmp(id, GANCHOS[i].id) == 0) return i;
        }
    }
    return -1;
}

bool leerLluvia(JsonVariant valor) {
    if (valor.isNull()) return false;
    if (valor.is<bool>()) return valor.as<bool>();
    if (valor.is<int>()) return valor.as<int>() != 0;
    if (valor.is<const char*>()) {
        const char* s = valor.as<const char*>();
        if (!s) return false;
        if (strcmp(s, "true") == 0 || strcmp(s, "si") == 0 || strcmp(s, "SI") == 0 || strcmp(s, "1") == 0) {
            return true;
        }
    }
    return false;
}

void alRecibirComando(char* topic, byte* payload, unsigned int length) {
    (void)topic;
    char texto[700];
    if (length >= sizeof(texto)) length = sizeof(texto) - 1;
    memcpy(texto, payload, length);
    texto[length] = '\0';

    Serial.print("Comando: ");
    Serial.println(texto);

#if ARDUINOJSON_VERSION_MAJOR >= 7
    JsonDocument doc;
#else
    StaticJsonDocument<768> doc;
#endif
    DeserializationError error = deserializeJson(doc, texto);
    if (error) {
        Serial.print("JSON invalido: ");
        Serial.println(error.c_str());
        mostrarLineas("Comando raro", "revisar JSON");
        return;
    }

    int gpio = doc["gpio"].isNull() ? 0 : doc["gpio"].as<int>();
    const char* led = doc["led"] | "";
    const char* prenda = doc["prenda"] | "";
    int indice = indicePorComando(gpio, led, prenda);
    if (indice < 0) {
        mostrarLineas("Comando raro", "sin prenda");
        return;
    }

    const char* modoCmd = doc["modo"] | "";
    if (demoPorFallo && strcmp(modoCmd, "real") == 0) {
        modoDemo = false;
        demoPorFallo = false;
        Serial.println("Llego el comando real. Salgo del demo automatico.");
    } else if (strcmp(modoCmd, "demo") == 0) {
        modoDemo = true;
    }

    if (!doc["temperatura"].isNull()) {
        temperatura = doc["temperatura"].as<float>();
        if (modoDemo) ultimaTempDemo = temperatura;
    }
    bool lluvia = leerLluvia(doc["lluvia"]);
    if (modoDemo) lluviaDemo = lluvia;

    const char* nombre = doc["nombre"] | "";
    if (!nombre[0]) nombre = GANCHOS[indice].nombre;
    const char* playlist = doc["playlist_nombre"] | "";
    const char* clima = doc["clima"] | "";
    const char* segunda = playlist[0] ? playlist : (clima[0] ? clima : "Sin lista");

    prendaActual = indice;
    esperandoComando = false;
    arranqueResuelto = true;
    encenderLed(indice);
    mostrarPrenda(nombre, segunda);

    Serial.print("LED GPIO ");
    Serial.print(GANCHOS[indice].gpio);
    Serial.print(" ");
    Serial.println(GANCHOS[indice].nombre);
}

// ----------------- Red, sin esperas largas -----------------
void mantenerWiFi(unsigned long ahora) {
    if (WiFi.status() == WL_CONNECTED) {
        if (!wifiAvisado) {
            wifiAvisado = true;
            Serial.print("WiFi OK. IP ");
            Serial.println(WiFi.localIP());
            if (!hayDatoEnPantalla && !esperandoComando) {
                mostrarLineas("WiFi listo", "Broker MQTT...");
            }
        }
        return;
    }

    wifiAvisado = false;
    if (ahora - ultimoIntentoWifiMs < 10000) return;
    ultimoIntentoWifiMs = ahora;
    Serial.println("Reintento WiFi Wokwi-GUEST...");
    WiFi.disconnect(false);
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS, WIFI_CHANNEL);
}

void mantenerMqtt(unsigned long ahora) {
    if (WiFi.status() != WL_CONNECTED) return;

    if (!mqtt.connected()) {
        // connect() puede tardar hasta el socket timeout (3 s).
        // No es un delay() de la lógica: el resto de los tiempos va con millis().
        if (ahora - ultimoIntentoMqttMs < REINTENTO_MQTT_MS) return;
        ultimoIntentoMqttMs = ahora;
        Serial.println("Conectando al broker MQTT...");
        if (!hayDatoEnPantalla) mostrarLineas("WiFi listo", "Broker MQTT...");
        if (!mqtt.connect(MQTT_CLIENT_ID)) {
            Serial.print("MQTT no conecto. rc=");
            Serial.println(mqtt.state());
            return;
        }
        mqtt.subscribe(TOPIC_COMANDOS);
        Serial.print("MQTT OK. Escucho ");
        Serial.println(TOPIC_COMANDOS);
    }

    mqtt.loop();

    if (!consultaInicialPublicada && (ahora - ultimoIntentoInicioMs >= 4000)) {
        ultimoIntentoInicioMs = ahora;
        if (demoPorFallo) {
            // El demo fue solo porque no había red. Ahora que hay MQTT,
            // pedimos el clima real. Si el publish falla, vuelve el demo.
            bool estaba = modoDemo;
            float tempAntes = temperatura;
            modoDemo = false;
            if (!publicarEvento("consultar", "inicio", false)) {
                modoDemo = estaba;
                temperatura = tempAntes;
            }
        } else if (modoDemo) {
            publicarEvento("modo", "inicio", false);
        } else {
            publicarEvento("consultar", "inicio", false);
        }
    }
}

void controlarEspera(unsigned long ahora) {
    if (!esperandoComando) return;
    if (ahora - publicadoMs < ESPERA_COMANDO_MS) return;
    Serial.println("Pasaron 15 s sin comando de n8n.");
    arranqueResuelto = true;
    alFallarRed("n8n no respondio");
}

void controlarConsultaPeriodica(unsigned long ahora) {
    if (modoDemo || esperandoComando || !consultaInicialPublicada) return;
    if (!mqtt.connected()) return;
    if (ahora - ultimaConsultaMs < INTERVALO_CONSULTA_MS) return;
    ultimaConsultaMs = ahora;
    publicarEvento("consultar", "auto", false);
}

void controlarArranque(unsigned long ahora) {
    if (arranqueResuelto || esperandoComando) return;
    if (ahora - inicioMs < GRACIA_ARRANQUE_MS) return;
    arranqueResuelto = true;
    if (!consultaInicialPublicada) {
        alFallarRed("sin comando al arrancar");
    }
}

// ----------------- Pulsador -----------------
void alternarDemoManual() {
    demoPorFallo = false;
    if (modoDemo) {
        modoDemo = false;
        lluviaDemo = false;
        Serial.println("Salgo del DEMO. Pido el clima real.");
        publicarEvento("consultar", "boton", true);
    } else {
        modoDemo = true;
        temperatura = leerTempPot();
        ultimaTempDemo = temperatura;
        ultimoPubPotMs = millis();
        Serial.println("Entro en DEMO. Gira el potenciometro (0 a 40 C).");
        publicarEvento("modo", "boton", true);
    }
}

void procesarBoton(unsigned long ahora) {
    int lectura = digitalRead(PIN_BOTON);
    if (lectura != ultimoEstadoBoton) {
        ultimoCambioBotonMs = ahora;
        ultimoEstadoBoton = lectura;
    }
    if ((ahora - ultimoCambioBotonMs) < DEBOUNCE_MS) return;

    if (lectura != estadoBotonEstable) {
        estadoBotonEstable = lectura;
        if (estadoBotonEstable == LOW) {
            inicioPulsacionMs = ahora;
            pulsacionLargaHecha = false;
        } else if (!pulsacionLargaHecha && (ahora - inicioPulsacionMs) >= DEBOUNCE_MS) {
            if (modoDemo) {
                lluviaDemo = !lluviaDemo;
                temperatura = leerTempPot();
                ultimaTempDemo = temperatura;
                Serial.println(lluviaDemo ? "Lluvia simulada: SI" : "Lluvia simulada: NO");
                publicarEvento("lluvia", "boton", true);
            } else {
                publicarEvento("consultar", "boton", true);
            }
        }
    }

    if (estadoBotonEstable == LOW && !pulsacionLargaHecha &&
        (ahora - inicioPulsacionMs) >= LARGA_MS) {
        pulsacionLargaHecha = true;
        alternarDemoManual();
    }
}

void procesarPot(unsigned long ahora) {
    if (!modoDemo) return;
    if (ahora - ultimoCambioPotMs < 400) return;
    ultimoCambioPotMs = ahora;

    float t = leerTempPot();
    float diferencia = t - ultimaTempDemo;
    if (diferencia < 0) diferencia = -diferencia;
    if (ultimaTempDemo > -100.0f && diferencia < 0.4f) return;
    if (ultimaTempDemo > -100.0f && (ahora - ultimoPubPotMs) < 1200) return;

    ultimaTempDemo = t;
    temperatura = t;
    ultimoPubPotMs = ahora;
    publicarEvento("temperatura", "pote", true);
}

// ----------------- Setup / loop -----------------
void setup() {
    Serial.begin(115200);
    delay(200);  // solo para que el monitor serie no pierda el cartel
    Serial.println();
    Serial.println("=== Armario inteligente · Gabriela Sacher ===");
    Serial.println("La prenda la decide n8n. Este ESP32 publica y obedece.");
    Serial.print("Eventos:  ");
    Serial.println(TOPIC_EVENTOS);
    Serial.print("Comandos: ");
    Serial.println(TOPIC_COMANDOS);

    for (int i = 0; i < CANT_GANCHOS; i++) {
        pinMode(GANCHOS[i].gpio, OUTPUT);
        digitalWrite(GANCHOS[i].gpio, LOW);
    }
    pinMode(PIN_BOTON, INPUT_PULLUP);
    pinMode(PIN_POT, INPUT);
    analogReadResolution(12);

    Wire.begin(PIN_SDA, PIN_SCL);
    lcd.init();
    lcd.backlight();
    mostrarLineas("Armario IoT", "Conectando WiFi");

    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS, WIFI_CHANNEL);
    inicioMs = millis();
    ultimoIntentoWifiMs = inicioMs;

    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(alRecibirComando);
    mqtt.setBufferSize(1024);  // el comando trae la URL de Spotify
    mqtt.setSocketTimeout(3);
    mqtt.setKeepAlive(30);

    Serial.println("Corta: consultar o alternar lluvia.");
    Serial.println("Larga: modo demo. Pote: 0 a 40 C, solo en demo.");
}

void loop() {
    unsigned long ahora = millis();
    mantenerWiFi(ahora);
    mantenerMqtt(ahora);
    procesarBoton(ahora);
    procesarPot(ahora);
    controlarEspera(ahora);
    controlarConsultaPeriodica(ahora);
    controlarArranque(ahora);

    // Cede el CPU al WiFi. No mide tiempos: eso lo hace millis().
    delay(10);
}
