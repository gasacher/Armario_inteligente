# Armario inteligente

Trabajo de Internet de las Cosas de Gabriela Sacher. Un ESP32 simulado en Wokwi publica el clima y espera el comando que arma n8n con la planilla. La página muestra el gancho encendido y la lista de Spotify de esa prenda.

## Cómo está armado

| Pieza | Dónde | Qué hace |
|---|---|---|
| Simulación | `sketch.ino`, `diagram.json`, `libraries.txt` | ESP32, LCD, cinco LEDs, pulsador y potenciómetro |
| Planilla | `datos/Config_Base.csv`, `datos/Historial_Logs.csv` | Reglas de prenda y el historial que escribe n8n |
| Página | `index.html`, `css/estilos.css`, `js/app.js` | Tablero que publica eventos y muestra el comando |
| Consigna y guía | `docs/` | El enunciado, la guía de Wokwi y el texto para la profesora |

Tópicos MQTT, broker `broker.hivemq.com`:

- Publica: `curso/comision/gabriela/eventos`
- Escucha: `curso/comision/gabriela/comandos`
- ESP32: puerto TCP `1883`
- Página: WebSocket seguro, puerto `8884`, path `/mqtt`

## Seguir en Wokwi

1. Entrá a [wokwi.com/projects/new/esp32](https://wokwi.com/projects/new/esp32).
2. Reemplazá `sketch.ino` y `diagram.json` por los de este proyecto.
3. En el Library Manager agregá las tres librerías de `libraries.txt`: ArduinoJson, LiquidCrystal I2C y PubSubClient.
4. Guardá el proyecto con tu cuenta y dale a Start. El monitor serie va a 115200.

Pulsación corta: consulta el clima, o en demo alterna la lluvia. Pulsación larga (1,5 s): entra o sale del modo demo. El potenciómetro, solo en demo, simula de 0 a 40 °C.

## Ver la página

Hace falta un servidor estático, no alcanza con abrir el archivo suelto, porque el navegador bloquea el módulo de la página en `file://`.

```bash
python3 -m http.server 4178
```

Abrí `http://127.0.0.1:4178`. **Pedir consulta** publica un evento real. **Marcar lluvia** publica un evento de demo. El gancho y la playlist cambian cuando llega un comando al tópico de comandos.

Para GitHub Pages, la página ya tiene `index.html` en la raíz y las rutas en minúsculas.

## n8n

El flujo está en `n8n/armario-inteligente.json`. En n8n: menú del workflow, **Import from File**, y elegí ese archivo.

Después conectá dos credenciales y activá el flujo:

- MQTT, en los dos nodos MQTT: host `broker.hivemq.com`, puerto `1883`, sin usuario.
- Google Sheets, en los dos nodos de planilla, con `gabriela.sacher@gmail.com`. La planilla ya está elegida.

El MQTT Trigger solo escucha con el flujo activo. Si el comando no llega en 15 segundos, el ESP32 enciende el LED con las mismas reglas y el LCD dice `Local sin n8n`.
