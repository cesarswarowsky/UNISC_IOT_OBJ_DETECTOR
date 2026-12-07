#include "wifi_setup.h"
#include "capture_bmp.h"
#include "model_store.h"
#include <Arduino.h>
#include <ctype.h>
#include <strings.h>

extern "C" {
#include "fpioa.h"
#include "uart.h"
}

namespace wifiSetup {
namespace {
constexpr auto EspUart = UART_DEVICE_2;
constexpr int PowerPin = 0;
constexpr int EnablePin = 8;
constexpr size_t RxCapacity = 8192;
constexpr size_t HttpCapacity = 4096;
constexpr int LinkCount = 5;
constexpr unsigned long RequestTimeout = 5000;
constexpr unsigned long PreviewTimeout = 15000;
constexpr char PortalAddress[] = "192.168.4.1";

char rx[RxCapacity];
volatile size_t rxRead = 0;
volatile size_t rxWrite = 0;
bool initialized = false;
State current = State::Idle;
Preview previewMode = Preview::Inactive;
unsigned long previewContact = 0;
const char* status = "";
char portalPassword[13] = "12345678";
char portalToken[13]{};
char ip[16]{};
char pendingSsid[33]{};
char pendingPassword[65]{};
char line[100]{};
size_t lineLength = 0;
size_t payloadLeft = 0;
int payloadLink = -1;
bool joining = false;
bool captureServer = false;
bool waitForAddress = false;
unsigned long nextAddressCheck = 0;
unsigned long reconnectStarted = 0;
bool reconnectRequested = false;
bool portalOpenedOffline = false;
int captureLink = -1;
bool sendingCapture = false;
size_t captureOffset = 0;
uint16_t capturedFrame[FrameWidth * FrameHeight];

struct Request {
    char data[HttpCapacity]{};
    size_t length = 0;
    unsigned long changedAt = 0;
    bool tooLarge = false;
};
Request requests[LinkCount];

int receiveInterrupt(void*) {
    char byte;
    while (uart_receive_data(EspUart, &byte, 1) == 1) {
        const size_t next = (rxWrite + 1) % RxCapacity;
        if (next != rxRead) {
            rx[rxWrite] = byte;
            rxWrite = next;
        }
    }
    return 0;
}

int readByte() {
    if (rxRead == rxWrite) return -1;
    const unsigned char byte = rx[rxRead];
    rxRead = (rxRead + 1) % RxCapacity;
    return byte;
}

void write(const char* data) {
    uart_send_data(EspUart, data, strlen(data));
}

void writeBytes(const void* data, size_t length) {
    uart_send_data(EspUart, static_cast<const char*>(data), length);
}

bool waitFor(const char* expected, unsigned long timeout, char* response = nullptr, size_t capacity = 0) {
    const unsigned long start = millis();
    size_t used = 0;
    size_t length = 0;
    char reply[160]{};
    while (millis() - start < timeout) {
        const int byte = readByte();
        if (byte < 0) {
            delay(1);
            continue;
        }
        if (response && used + 1 < capacity) {
            response[used++] = static_cast<char>(byte);
            response[used] = '\0';
        }
        if (byte == '>' && strcmp(expected, ">") == 0) return true;
        if (byte == '\r') continue;
        if (byte == '\n') {
            if (strcmp(reply, expected) == 0) return true;
            if (strcmp(reply, "ERROR") == 0 || strcmp(reply, "FAIL") == 0 ||
                strcmp(reply, "SEND FAIL") == 0 || strncmp(reply, "busy", 4) == 0) return false;
            length = 0;
            reply[0] = '\0';
        } else if (length + 1 < sizeof(reply)) {
            reply[length++] = static_cast<char>(byte);
            reply[length] = '\0';
        }
    }
    return false;
}

bool command(const char* instruction, unsigned long timeout = 1200, char* response = nullptr,
             size_t capacity = 0) {
    write(instruction);
    write("\r\n");
    return waitFor("OK", timeout, response, capacity);
}

void configureUart(int baud) {
    uart_configure(EspUart, baud, UART_BITWIDTH_8BIT, UART_STOP_1, UART_PARITY_NONE);
    uart_set_receive_trigger(EspUart, UART_RECEIVE_FIFO_1);
    uart_irq_register(EspUart, UART_RECEIVE, receiveInterrupt, nullptr, 4);
}

bool initialize() {
    if (initialized) return true;
    pinMode(PowerPin, OUTPUT);
    digitalWrite(PowerPin, LOW);
    pinMode(EnablePin, OUTPUT);
    digitalWrite(EnablePin, LOW);
    delay(60);
    fpioa_set_function(6, FUNC_UART2_RX);
    fpioa_set_function(7, FUNC_UART2_TX);
    uart_init(EspUart);
    configureUart(115200);
    digitalWrite(EnablePin, HIGH);
    delay(650);
    rxRead = rxWrite;
    if (!command("AT", 500)) {
        configureUart(921600);
        rxRead = rxWrite;
        if (!command("AT", 500)) return false;
    }
    initialized = command("ATE0");
    return initialized;
}

bool readAddress() {
    char response[240]{};
    ip[0] = '\0';
    if (!command("AT+CIFSR", 1200, response, sizeof(response))) return false;
    const char* start = strstr(response, "STAIP,\"");
    if (!start) return false;
    start += strlen("STAIP,\"");
    const char* end = strchr(start, '"');
    if (!end || end == start || end - start >= static_cast<int>(sizeof(ip))) return false;
    for (const char* p = start; p != end; ++p) {
        if (*p != '.' && !isdigit(static_cast<unsigned char>(*p))) return false;
    }
    memcpy(ip, start, end - start);
    ip[end - start] = '\0';
    return strcmp(ip, "0.0.0.0") != 0;
}

void setState(State value, const char* detail = "") {
    current = value;
    status = detail;
    Serial.printf("Wi-Fi: %s\n", detail);
}

void stopServer() {
    command("AT+CIPSERVER=0,1", 500);
    // Some older ESP-AT builds accept only one argument.
    command("AT+CIPSERVER=0", 500);
    captureServer = false;
    captureLink = -1;
    sendingCapture = false;
    endPreview();
}

bool startServer() {
    lineLength = payloadLeft = 0;
    for (auto& request : requests) request = {};
    return command("AT+CIPMUX=1") && command("AT+CIPSERVER=1,80");
}

void stationReady(bool saved) {
    waitForAddress = false;
    reconnectRequested = false;
    captureServer = startServer();
    setState(State::Connected, captureServer ?
             (saved ? "Conectado ao Wi-Fi" : "Conectado sem salvar a rede") :
             "Wi-Fi conectado. Captura indisponivel.");
    if (captureServer) Serial.printf("Captura HTTP: http://%s/captura\n", ip);
}

bool launchPortal(const char* detail) {
    ip[0] = '\0';
    stopServer();
    char ap[90];
    snprintf(ap, sizeof(ap), "AT+CWSAP_CUR=\"UNISC-Detector\",\"%s\",6,3", portalPassword);
    const struct {
        const char* commandText;
        const char* error;
    } steps[] = {
        {"AT+CWMODE_CUR=2", "Falha no modo ponto de acesso"},
        {ap, "Falha ao criar a rede temporaria"},
        {"AT+CIPAP_CUR=\"192.168.4.1\"", "Falha ao configurar IP do portal"}
    };
    for (const auto& step : steps) {
        bool applied = false;
        for (int attempt = 0; attempt < 2 && !applied; ++attempt) {
            if (attempt) {
                delay(400);
                rxRead = rxWrite;
            }
            applied = command(step.commandText, 4000);
        }
        if (!applied) {
            command("AT+CWMODE_CUR=1");
            setState(State::Error, step.error);
            return false;
        }
        delay(300);
    }
    if (!startServer()) {
        command("AT+CWMODE_CUR=1");
        setState(State::Error, "Falha ao iniciar servidor do portal");
        return false;
    }
    setState(State::Portal, detail);
    return true;
}

// The ESP parses quoted AT arguments. Escape separators and never accept control bytes.
void quote(const char* value, char* escaped) {
    for (; *value; ++value) {
        if (*value == '\\' || *value == '"' || *value == ',') *escaped++ = '\\';
        *escaped++ = *value;
    }
    *escaped = '\0';
}

bool join(const char* variant) {
    char escapedSsid[65];
    char escapedPassword[129];
    char instruction[230];
    quote(pendingSsid, escapedSsid);
    quote(pendingPassword, escapedPassword);
    snprintf(instruction, sizeof(instruction), "AT+CWJAP_%s=\"%s\",\"%s\"", variant,
             escapedSsid, escapedPassword);
    return command(instruction, 18000);
}

void connectPending() {
    joining = false;
    stopServer();
    const bool connected = command("AT+CWMODE_CUR=1") && join("CUR") && readAddress();
    if (connected) {
        const bool saved = join("DEF") && command("AT+CWMODE_DEF=1") && command("AT+CWAUTOCONN=1");
        const bool hasAddress = readAddress();
        memset(pendingPassword, 0, sizeof(pendingPassword));
        memset(pendingSsid, 0, sizeof(pendingSsid));
        if (hasAddress) {
            stationReady(saved);
            return;
        }
    }
    memset(pendingPassword, 0, sizeof(pendingPassword));
    memset(pendingSsid, 0, sizeof(pendingSsid));
    launchPortal("Falha na conexao. Tente novamente.");
}

int hex(int character) {
    if (character >= '0' && character <= '9') return character - '0';
    character = tolower(static_cast<unsigned char>(character));
    return character >= 'a' && character <= 'f' ? character - 'a' + 10 : -1;
}

bool formValue(const char* body, const char* name, char* value, size_t capacity) {
    const size_t keyLength = strlen(name);
    while (*body) {
        const char* end = strchr(body, '&');
        if (!end) end = body + strlen(body);
        if (end - body > static_cast<int>(keyLength) &&
            strncmp(body, name, keyLength) == 0 && body[keyLength] == '=') {
            size_t length = 0;
            for (const char* input = body + keyLength + 1; input < end; ++input) {
                unsigned char byte = *input;
                if (byte == '+') byte = ' ';
                else if (byte == '%') {
                    if (end - input < 3) return false;
                    const int high = hex(input[1]);
                    const int low = hex(input[2]);
                    if (high < 0 || low < 0) return false;
                    byte = (high << 4) | low;
                    input += 2;
                }
                if (byte < 32 || byte == 127 || length + 1 >= capacity) return false;
                value[length++] = byte;
            }
            value[length] = '\0';
            return true;
        }
        body = *end ? end + 1 : end;
    }
    return false;
}

void closeLink(int link) {
    char instruction[24];
    snprintf(instruction, sizeof(instruction), "AT+CIPCLOSE=%d", link);
    command(instruction, 450);
    requests[link] = {};
}

bool sendBlock(int link, const void* data, size_t length, const void* extra = nullptr,
               size_t extraLength = 0) {
    char instruction[32];
    snprintf(instruction, sizeof(instruction), "AT+CIPSEND=%d,%u", link,
             static_cast<unsigned>(length + extraLength));
    write(instruction);
    write("\r\n");
    if (!waitFor(">", 850)) return false;
    writeBytes(data, length);
    if (extraLength) writeBytes(extra, extraLength);
    return waitFor("SEND OK", 1800);
}

void reply(int link, const char* code, const char* body,
           const char* type = "text/html; charset=utf-8") {
    char header[200];
    snprintf(header, sizeof(header),
             "HTTP/1.1 %s\r\nContent-Type: %s\r\n"
             "Cache-Control: no-store\r\nConnection: close\r\nContent-Length: %u\r\n\r\n",
             code, type, static_cast<unsigned>(strlen(body)));
    const size_t length = strlen(body);
    constexpr size_t BlockBytes = 1280;
    size_t sent = length < BlockBytes ? length : BlockBytes;
    bool ok = sendBlock(link, header, strlen(header), body, sent);
    while (ok && sent < length) {
        const size_t remaining = length - sent;
        const size_t block = remaining < BlockBytes ? remaining : BlockBytes;
        ok = sendBlock(link, body + sent, block);
        sent += block;
    }
    closeLink(link);
}

void finishCapture(bool complete) {
    closeLink(captureLink);
    captureLink = -1;
    sendingCapture = false;
    if (previewMode != Preview::Inactive) previewContact = millis();
    Serial.println(complete ? "Captura HTTP enviada: 320x240 BMP" : "Captura HTTP interrompida");
}

void sendCapture(const uint16_t* (*capture)()) {
    if (!sendingCapture) {
        const uint16_t* frame = capture();
        if (!frame) {
            reply(captureLink, "503 Service Unavailable", "Camera indisponivel.");
            captureLink = -1;
            return;
        }
        memcpy(capturedFrame, frame, captureBmp::PixelBytes);
        if (previewMode == Preview::Live) {
            previewMode = Preview::Frozen;
            previewContact = millis();
        }
        char header[210];
        snprintf(header, sizeof(header),
                 "HTTP/1.1 200 OK\r\nContent-Type: image/bmp\r\n"
                 "Cache-Control: no-store\r\nConnection: close\r\nContent-Length: %u\r\n\r\n",
                 static_cast<unsigned>(captureBmp::FileBytes));
        if (!sendBlock(captureLink, header, strlen(header), captureBmp::Header, sizeof(captureBmp::Header))) {
            finishCapture(false);
            return;
        }
        captureOffset = 0;
        sendingCapture = true;
        return;
    }
    constexpr size_t BlockBytes = 1280;
    const size_t remaining = captureBmp::PixelBytes - captureOffset;
    const size_t length = remaining < BlockBytes ? remaining : BlockBytes;
    const auto* bytes = reinterpret_cast<const uint8_t*>(capturedFrame);
    if (!sendBlock(captureLink, bytes + captureOffset, length)) {
        finishCapture(false);
        return;
    }
    captureOffset += length;
    if (captureOffset == captureBmp::PixelBytes) finishCapture(true);
}

void processStationRequest(int link, const char* request) {
    if (strncmp(request, "POST /preview/start ", 20) == 0) {
        if (captureLink >= 0) {
            reply(link, "409 Conflict", "Captura em andamento.");
        } else {
            previewMode = Preview::Live;
            previewContact = millis();
            reply(link, "200 OK", "Ao vivo", "text/plain");
        }
    } else if (strncmp(request, "POST /preview/ping ", 19) == 0) {
        if (previewMode == Preview::Inactive) {
            reply(link, "409 Conflict", "Previa encerrada.");
        } else {
            previewContact = millis();
            reply(link, "200 OK", "Ativo", "text/plain");
        }
    } else if (strncmp(request, "GET /captura ", 13) == 0) {
        if (captureLink >= 0) {
            if (link != captureLink) reply(link, "503 Service Unavailable", "Captura em andamento.");
        } else {
            captureLink = link;
            requests[link] = {};
        }
    } else if (strncmp(request, "GET /status ", 12) == 0) {
        char body[150];
        const char* previewState = previewMode == Preview::Live ? "ao_vivo" :
                                   previewMode == Preview::Frozen ? "congelada" : "inativa";
        snprintf(body, sizeof(body),
                 "{\"wifi\":\"conectado\",\"largura\":320,\"altura\":240,\"ocupado\":%s,\"previa\":\"%s\"}",
                 captureLink >= 0 ? "true" : "false", previewState);
        reply(link, "200 OK", body, "application/json");
    } else if (strncmp(request, "GET / ", 6) == 0) {
        constexpr char page[] = R"HTML(<!doctype html><html lang="pt-BR"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Detector UNISC</title>
<style>
body{font:18px system-ui;color:#1c467b;max-width:32rem;margin:2rem auto;padding:0 1rem}
button,a{display:inline-block;background:#13579e;color:white;padding:.7rem 1rem;border:0;font:inherit}
button:disabled{opacity:.65}[hidden]{display:none}img{display:block;max-width:100%;height:auto}
</style>
<h1>Detector UNISC</h1>
<button id="capture" type="button" disabled>Capturar foto</button>
<a id="save" download="captura-unisc.bmp" hidden>Salvar foto</a>
<p id="status" role="status">Ativando a câmera no LCD…</p>
<img id="photo" alt="Foto capturada pela OV2640" width="320" height="240" hidden>
<script>
const button=document.querySelector('#capture'),save=document.querySelector('#save');
const status=document.querySelector('#status'),photo=document.querySelector('#photo');
let url,mode='idle',busy=false,ping=null;
const post=path=>fetch(path,{method:'POST',cache:'no-store'});
function setMode(next,text){
  mode=next;
  button.textContent=next==='live'?'Capturar foto':'Voltar ao vivo';
  status.textContent=text;
}
async function run(action){
  if(busy)return;
  busy=true;
  button.disabled=true;
  try{
    if(ping)await ping;
    await action();
  }catch(e){setMode('idle','Falha na comunicação. Clique em Voltar ao vivo para tentar novamente.')}
  finally{busy=false;button.disabled=false}
}
async function start(){
  if(!(await post('/preview/start')).ok)throw Error();
  setMode('live','Enquadre pelo LCD. Ao capturar, o quadro ficará congelado.');
}
async function capture(){
  if(mode!=='live'){await start();return}
  status.textContent='Recebendo a foto congelada no LCD…';
  const response=await fetch('/captura',{cache:'no-store'});
  if(!response.ok||!response.headers.get('Content-Type')?.startsWith('image/bmp'))throw Error();
  const next=URL.createObjectURL(await response.blob());
  if(url)URL.revokeObjectURL(url);
  url=next;
  photo.src=url;photo.hidden=false;save.href=url;save.hidden=false;
  setMode('frozen','Foto recebida. Clique em Voltar ao vivo para preparar outra captura.');
}
button.onclick=()=>run(capture);
setInterval(()=>{
  if(!busy&&!ping&&mode!=='idle'){
    ping=post('/preview/ping').then(response=>{
      if(!response.ok)setMode('idle','Prévia encerrada. Clique em Voltar ao vivo para reativar.');
    }).catch(()=>setMode('idle','Conexão indisponível.')).finally(()=>ping=null);
  }
},4000);
run(start);
</script></html>)HTML";
        reply(link, "200 OK", page);
    } else {
        reply(link, "404 Not Found", "Use /captura ou /status.");
    }
}

void processModelRequest(int link, Request& request, const char* headersEnd) {
    if (!modelStore::available()) {
        reply(link, "503 Service Unavailable", "Flash indisponivel.");
        return;
    }
    if (strncmp(request.data, "GET /models ", 12) == 0) {
        char json[650];
        size_t length = snprintf(json, sizeof(json), "{\"generation\":%lu,\"capacity\":%u,\"max_bytes\":%lu,\"models\":[",
                                 static_cast<unsigned long>(modelStore::generation()),
                                 static_cast<unsigned>(modelStore::Capacity),
                                 static_cast<unsigned long>(modelStore::MaxBytes));
        bool first = true;
        for (size_t i = 0; i < modelStore::Capacity; ++i) {
            const auto& entry = modelStore::entries()[i];
            if (!entry.size) continue;
            length += snprintf(json + length, sizeof(json) - length, "%s{\"id\":%u,\"name\":\"%s\",\"size\":%lu}",
                               first ? "" : ",", static_cast<unsigned>(i), entry.name,
                               static_cast<unsigned long>(entry.size));
            first = false;
        }
        strcpy(json + length, "]}");
        reply(link, "200 OK", json, "application/json");
        return;
    }
    size_t size = 0;
    for (const char* header = strstr(request.data, "\r\n"); header && header < headersEnd;) {
        header += 2;
        if (strncasecmp(header, "Content-Length:", 15) == 0) {
            size = strtoul(header + 15, nullptr, 10);
            break;
        }
        header = strstr(header, "\r\n");
    }
    const char* body = headersEnd + 4;
    const size_t bodyOffset = body - request.data;
    if (size > modelStore::ChunkBytes || size >= HttpCapacity - bodyOffset) {
        reply(link, "413 Content Too Large", "Bloco muito grande.");
        return;
    }
    if (request.length < bodyOffset + size) return;

    unsigned code, revision, offset;
    int replace;
    char end;
    bool ok;
    if (sscanf(request.data, "POST /models/begin/%d/%u/%u%c", &replace, &revision, &code, &end) == 4 && end == ' ') {
        ok = modelStore::authorized(code) && modelStore::begin(body, size, replace, revision);
    } else if (sscanf(request.data, "POST /models/chunk/%u/%u%c", &offset, &code, &end) == 3 && end == ' ') {
        ok = modelStore::authorized(code) && modelStore::append(offset, body, size);
    } else if (sscanf(request.data, "POST /models/commit/%u%c", &code, &end) == 2 && end == ' ') {
        ok = size == 0 && modelStore::authorized(code) && modelStore::commit();
    } else if (sscanf(request.data, "POST /models/delete/%u/%u/%u%c", &offset, &revision, &code, &end) == 4 && end == ' ') {
        ok = size == 0 && modelStore::authorized(code) && modelStore::remove(offset, revision);
    } else {
        reply(link, "404 Not Found", "Operacao desconhecida.");
        return;
    }
    reply(link, ok ? "200 OK" : "409 Conflict", ok ? "OK" : "Confira o codigo, o catalogo e o pacote.");
}

void processRequest(int link) {
    Request& request = requests[link];
    if (request.tooLarge) {
        reply(link, "413 Content Too Large", "Pedido muito grande.");
        return;
    }
    char* const headersEnd = strstr(request.data, "\r\n\r\n");
    if (!headersEnd) return;
    if (captureServer) {
        if (strncmp(request.data, "GET /models ", 12) == 0 || strncmp(request.data, "POST /models/", 13) == 0) {
            processModelRequest(link, request, headersEnd);
        } else {
            processStationRequest(link, request.data);
        }
        return;
    }
    if (strncmp(request.data, "GET / ", 6) == 0) {
        char page[1300];
        snprintf(page, sizeof(page),
                 "<!doctype html><html lang=pt-BR><meta charset=utf-8>"
                 "<meta name=viewport content='width=device-width,initial-scale=1'>"
                 "<title>Wi-Fi do detector UNISC</title>"
                 "<style>body{font:18px system-ui;color:#1c467b;margin:2rem auto;padding:0 1rem;max-width:30rem}"
                 "input,button{display:block;box-sizing:border-box;width:100%%;padding:.7rem;margin:.4rem 0 1rem}"
                 "button{background:#13579e;color:white;border:0;font:inherit}</style>"
                 "<h1>Configurar Wi-Fi</h1><p>Detector de objetos UNISC</p>"
                 "<form method=post action=/wifi><input type=hidden name=token value='%s'>"
                 "<label>Nome da rede<input name=ssid maxlength=32 required></label>"
                 "<label>Senha<input type=password name=senha maxlength=64></label>"
                 "<button>Conectar</button></form>"
                 "<p>Acompanhe o resultado no LCD. A rede temporária será desconectada durante o teste.</p></html>",
                 portalToken);
        reply(link, "200 OK", page);
        return;
    }
    if (strncmp(request.data, "POST /wifi ", 11) != 0) {
        reply(link, "404 Not Found", "Abra http://192.168.4.1 para configurar.");
        return;
    }
    unsigned long contentLength = 0;
    for (const char* header = strstr(request.data, "\r\n"); header && header < headersEnd;) {
        header += 2;
        if (strncasecmp(header, "Content-Length:", 15) == 0) {
            contentLength = strtoul(header + 15, nullptr, 10);
            break;
        }
        header = strstr(header, "\r\n");
    }
    char* const body = headersEnd + 4;
    const size_t offset = body - request.data;
    if (contentLength == 0 || contentLength > HttpCapacity - 1 - offset) {
        reply(link, "400 Bad Request", "Formulario invalido.");
        return;
    }
    if (request.length < offset + contentLength) return;
    body[contentLength] = '\0';
    char token[sizeof(portalToken)]{};
    const bool valid = formValue(body, "token", token, sizeof(token)) &&
                       strcmp(token, portalToken) == 0 &&
                       formValue(body, "ssid", pendingSsid, sizeof(pendingSsid)) && pendingSsid[0] &&
                       formValue(body, "senha", pendingPassword, sizeof(pendingPassword));
    if (!valid) {
        memset(pendingPassword, 0, sizeof(pendingPassword));
        reply(link, "400 Bad Request", "Dados invalidos. Volte e tente novamente.");
        return;
    }
    reply(link, "202 Accepted",
          "<!doctype html><meta charset=utf-8><p>Testando a conexão. Consulte o LCD do detector.</p>");
    setState(State::Connecting, "Testando rede selecionada...");
    joining = true;
}

void consume(char byte) {
    if (payloadLeft) {
        if (payloadLink >= 0) {
            Request& request = requests[payloadLink];
            request.changedAt = millis();
            if (request.length + 1 < sizeof(request.data)) {
                request.data[request.length++] = byte;
                request.data[request.length] = '\0';
            } else {
                request.tooLarge = true;
            }
        }
        if (--payloadLeft == 0 && payloadLink >= 0) processRequest(payloadLink);
        return;
    }
    if (byte == '\n' || byte == ':') {
        line[lineLength] = '\0';
        if (byte == ':' && strncmp(line, "+IPD,", 5) == 0) {
            int link = -1;
            unsigned length = 0;
            if (sscanf(line + 5, "%d,%u", &link, &length) == 2) {
                payloadLeft = length;
                payloadLink = link >= 0 && link < LinkCount ? link : -1;
            }
        } else if (line[0] >= '0' && line[0] < '0' + LinkCount &&
                   (strncmp(line + 1, ",CLOSED", 7) == 0 || strncmp(line + 1, ",CONNECT", 8) == 0)) {
            const int link = line[0] - '0';
            requests[link] = {};
            if (link == captureLink) {
                captureLink = -1;
                sendingCapture = false;
            }
        }
        lineLength = 0;
    } else if (byte != '\r' && lineLength + 1 < sizeof(line)) {
        line[lineLength++] = byte;
    }
}
}

void restore() {
    if (initialize() && command("AT+CWMODE_CUR=1")) {
        if (readAddress()) {
            stationReady(true);
        } else {
            waitForAddress = true;
            nextAddressCheck = millis();
        }
    }
}

void disconnect() {
    waitForAddress = false;
    reconnectRequested = false;
    joining = false;
    if (initialized) stopServer();
    digitalWrite(EnablePin, LOW);
    initialized = false;
    ip[0] = '\0';
    setState(State::Disconnected, "Wi-Fi desconectado");
}

void reconnect() {
    if (current == State::Connected && readAddress()) {
        if (!captureServer) stationReady(true);
        return;
    }
    disconnect();
    setState(State::Connecting, "Procurando a rede salva...");
    restore();
    if (waitForAddress) {
        reconnectStarted = millis();
        reconnectRequested = true;
    } else if (current != State::Connected) {
        setState(State::Error, "ESP8285 sem resposta");
    }
}

void open() {
    portalOpenedOffline = current == State::Disconnected;
    waitForAddress = false;
    reconnectRequested = false;
    if (!initialize()) {
        setState(State::Error, "ESP8285 sem resposta");
        return;
    }
    randomSeed(micros());
    // Para voltar a usar uma senha temporaria, reative a geracao abaixo.
    // snprintf(portalPassword, sizeof(portalPassword), "%06lX%06lX",
    //          random(0x1000000L), random(0x1000000L));
    snprintf(portalToken, sizeof(portalToken), "%06lX%06lX",
             random(0x1000000L), random(0x1000000L));
    launchPortal("Portal de configuracao ativo");
}

void poll(const uint16_t* (*capture)()) {
    if (joining) {
        connectPending();
        return;
    }
    if (waitForAddress && millis() - nextAddressCheck >= 4000) {
        nextAddressCheck = millis();
        if (readAddress()) {
            stationReady(true);
        } else if (reconnectRequested && millis() - reconnectStarted >= 22000) {
            waitForAddress = false;
            reconnectRequested = false;
            setState(State::Error, "Rede salva indisponivel");
        }
    }
    if (current != State::Portal && !captureServer) return;
    for (int byte = readByte(); byte >= 0 && !joining; byte = readByte()) {
        consume(static_cast<char>(byte));
    }
    if (!payloadLeft && captureLink >= 0) sendCapture(capture);
    if (previewMode != Preview::Inactive && captureLink < 0 && millis() - previewContact >= PreviewTimeout) {
        endPreview();
    }
    if (!payloadLeft && !joining) {
        const unsigned long now = millis();
        for (int link = 0; link < LinkCount; ++link) {
            if (requests[link].length && now - requests[link].changedAt >= RequestTimeout) closeLink(link);
        }
    }
}

void close() {
    if (reconnectRequested) {
        disconnect();
        return;
    }
    if (current == State::Portal || current == State::Connecting) {
        joining = false;
        reconnectRequested = false;
        memset(pendingSsid, 0, sizeof(pendingSsid));
        memset(pendingPassword, 0, sizeof(pendingPassword));
        if (portalOpenedOffline || !initialized) {
            disconnect();
            return;
        }
        stopServer();
        waitForAddress = command("AT+CWMODE_CUR=1");
        nextAddressCheck = millis();
        setState(State::Idle, "Portal encerrado");
    }
}

State state() { return current; }
Preview preview() { return previewMode; }
void endPreview() { previewMode = Preview::Inactive; }
const char* password() { return portalPassword; }
const char* address() { return current == State::Portal ? PortalAddress : ip; }
const char* message() { return status; }
}
