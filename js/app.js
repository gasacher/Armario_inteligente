/*
 * Tablero web del armario inteligente.
 * Publica en curso/comision/gabriela/eventos y escucha comandos.
 * El broker del curso es broker.hivemq.com, WebSocket seguro puerto 8884.
 */

const TOPICO_EVENTOS = "curso/comision/gabriela/eventos";
const TOPICO_COMANDOS = "curso/comision/gabriela/comandos";
const BROKER = "wss://broker.hivemq.com:8884/mqtt";

const estado = document.getElementById("estado");
const temperatura = document.getElementById("temperatura");
const clima = document.getElementById("clima");
const prenda = document.getElementById("prenda");
const gancho = document.getElementById("gancho");
const listaNombre = document.getElementById("lista-nombre");
const listaAyuda = document.getElementById("lista-ayuda");
const spotify = document.getElementById("spotify");
const btnConsulta = document.getElementById("btn-consulta");
const btnLluvia = document.getElementById("btn-lluvia");
const aviso = document.getElementById("aviso");
const ultimoEvento = document.getElementById("ultimo-evento");
const ganchos = document.querySelectorAll(".ganchos li");

let cliente = null;
let lluviaMarcada = false;
let ultimaTemperatura = null;

function fijarEstado(texto, clase) {
  estado.textContent = texto;
  estado.className = clase ? `estado ${clase}` : "estado";
}

function formatearTemp(valor) {
  const numero = Number(valor);
  if (!Number.isFinite(numero)) return "—";
  return `${numero.toFixed(1)} °C`;
}

function textoDe(valor, reemplazo) {
  if (valor === undefined || valor === null || valor === "") return reemplazo;
  return String(valor);
}

function urlEmbed(url) {
  if (typeof url !== "string" || !url) return "";
  let parsed;
  try {
    parsed = new URL(url);
  } catch {
    return "";
  }
  if (parsed.hostname !== "open.spotify.com") return "";
  const partes = parsed.pathname.split("/").filter(Boolean);
  const tipo = partes[0];
  const id = partes[1];
  if (!tipo || !id || !/^[A-Za-z0-9]+$/.test(id)) return "";
  return `https://open.spotify.com/embed/${tipo}/${id}`;
}

function apagarGanchos() {
  ganchos.forEach((item) => item.classList.remove("encendido"));
}

function buscarGancho(doc) {
  const gpio = Number(doc.gpio);
  const id = textoDe(doc.prenda || doc.led, "");
  let elegido = null;
  ganchos.forEach((item) => {
    const mismoPin = Number.isFinite(gpio) && gpio > 0 && Number(item.dataset.gpio) === gpio;
    const mismaPrenda = id && item.dataset.prenda === id;
    if (mismoPin || mismaPrenda) elegido = item;
  });
  return elegido;
}

function mostrarLista(doc) {
  const nombre = textoDe(doc.playlist_nombre, "");
  const embed = urlEmbed(doc.playlist_url);
  if (!nombre && !embed) {
    listaNombre.textContent = "La lista aparece con el comando";
    listaAyuda.textContent = "Cada prenda tiene una playlist en la planilla.";
    spotify.hidden = true;
    spotify.removeAttribute("src");
    return;
  }
  listaNombre.textContent = nombre || "Lista de la prenda";
  listaAyuda.textContent = "Sale de Config_Base, junto con la prenda.";
  if (embed) {
    spotify.hidden = false;
    if (spotify.src !== embed) spotify.src = embed;
  } else {
    spotify.hidden = true;
    spotify.removeAttribute("src");
  }
}

function aplicarComando(doc) {
  if (doc.temperatura !== undefined && doc.temperatura !== null && doc.temperatura !== "") {
    ultimaTemperatura = Number(doc.temperatura);
    temperatura.textContent = formatearTemp(doc.temperatura);
  }

  if (typeof doc.lluvia === "boolean") {
    clima.textContent = doc.lluvia ? "Lluvia" : textoDe(doc.clima, "Sin lluvia");
  } else {
    clima.textContent = textoDe(doc.clima, clima.textContent);
  }
  if (doc.clima) clima.textContent = String(doc.clima);

  const item = buscarGancho(doc);
  apagarGanchos();
  if (!item) {
    const marco = document.getElementById("foto-elegida");
    if (marco) marco.hidden = true;
    prenda.textContent = textoDe(doc.nombre, "Comando sin prenda");
    gancho.textContent = "Ninguno encendido";
    aviso.textContent = "Llegó un comando, pero no coincide con ningún gancho.";
    return;
  }

  item.classList.add("encendido");
  const etiqueta = item.querySelector(".etiqueta");
  const foto = item.querySelector("img");
  const marco = document.getElementById("foto-elegida");
  const fotoGrande = document.getElementById("foto-prenda");
  if (foto && marco && fotoGrande) {
    fotoGrande.src = foto.getAttribute("src");
    fotoGrande.alt = foto.alt;
    marco.hidden = false;
  }
  prenda.textContent = textoDe(doc.nombre, etiqueta ? etiqueta.textContent : item.dataset.prenda);
  gancho.textContent = `GPIO ${item.dataset.gpio} · ${etiqueta ? etiqueta.textContent : item.dataset.prenda}`;
  mostrarLista(doc);
  aviso.textContent = doc.modo === "demo" ? "Comando de demo aplicado." : "Comando aplicado.";
}

function mostrarEvento(doc, propio) {
  if (doc.temperatura !== undefined && doc.temperatura !== null && doc.temperatura !== "") {
    const numero = Number(doc.temperatura);
    if (Number.isFinite(numero)) {
      ultimaTemperatura = numero;
      temperatura.textContent = formatearTemp(numero);
    }
  }
  if (typeof doc.lluvia === "boolean" && !doc.clima) {
    clima.textContent = doc.lluvia ? "Lluvia" : "Sin lluvia";
  }
  const origen = propio ? "esta página" : textoDe(doc.origen, "el sistema");
  const accion = textoDe(doc.accion, "evento");
  ultimoEvento.textContent = `Último evento (${origen}): ${accion}`;
}

function publicar(accion) {
  if (!cliente || !cliente.connected) {
    aviso.textContent = "Todavía no hay conexión con el broker.";
    return;
  }

  const cuerpo = {
    alumno: "gabriela",
    accion,
    origen: "web",
    modo: accion === "consultar" ? "real" : "demo",
    lluvia: accion === "lluvia" ? lluviaMarcada : false,
  };
  if (accion !== "consultar" && ultimaTemperatura !== null && Number.isFinite(ultimaTemperatura)) {
    cuerpo.temperatura = Number(ultimaTemperatura.toFixed(1));
  }

  cliente.publish(TOPICO_EVENTOS, JSON.stringify(cuerpo));
  mostrarEvento(cuerpo, true);
  aviso.textContent = "Evento publicado. El gancho cambia cuando vuelve el comando.";
}

function conectar() {
  fijarEstado("Conectando al broker…", "");
  cliente = mqtt.connect(BROKER, {
    clientId: `gabriela-armario-web-${Math.random().toString(16).slice(2, 10)}`,
    clean: true,
    connectTimeout: 8000,
    reconnectPeriod: 3000,
  });

  cliente.on("connect", () => {
    fijarEstado("Conectada. Esperando un comando.", "ok");
    btnConsulta.disabled = false;
    btnLluvia.disabled = false;
    cliente.subscribe([TOPICO_EVENTOS, TOPICO_COMANDOS]);
  });

  cliente.on("reconnect", () => {
    fijarEstado("Reconectando al broker…", "");
    btnConsulta.disabled = true;
    btnLluvia.disabled = true;
  });

  cliente.on("offline", () => {
    fijarEstado("Sin conexión con el broker.", "mal");
    btnConsulta.disabled = true;
    btnLluvia.disabled = true;
  });

  cliente.on("error", () => {
    fijarEstado("El broker no respondió.", "mal");
  });

  cliente.on("message", (topic, payload) => {
    let doc;
    try {
      doc = JSON.parse(payload.toString());
    } catch {
      aviso.textContent = "Llegó un mensaje que no es JSON.";
      return;
    }
    if (!doc || typeof doc !== "object") return;
    if (topic === TOPICO_COMANDOS) aplicarComando(doc);
    if (topic === TOPICO_EVENTOS && doc.origen !== "web") mostrarEvento(doc, false);
  });
}

btnConsulta.addEventListener("click", () => publicar("consultar"));

btnLluvia.addEventListener("click", () => {
  lluviaMarcada = !lluviaMarcada;
  btnLluvia.textContent = lluviaMarcada ? "Sacar lluvia" : "Marcar lluvia";
  publicar("lluvia");
});

if (typeof mqtt === "undefined") {
  fijarEstado("No se cargó la librería MQTT.", "mal");
  aviso.textContent = "Revisá la conexión a internet y recargá la página.";
} else {
  conectar();
}
