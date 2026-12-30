#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <WebSocketsServer.h>
#include <Wire.h>

#define USE_OLED 1
#if USE_OLED
  #include <Adafruit_GFX.h>
  #include <Adafruit_SSD1306.h>
#endif

// ================= Wi-Fi Hotspot (AP) =================
const char* AP_SSID = "WEMOS_BOT_AP";
const char* AP_PASS = "12345678"; // কমপক্ষে 8 অক্ষর

// ================= Motor Pins =================
#define L_IN1 D5
#define L_IN2 D6
#define R_IN1 D7
#define R_IN2 D3

// ================= OLED Config =================
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_RESET -1
#define OLED_ADDR 0x3C

#if USE_OLED
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
#endif

ESP8266WebServer server(80);
WebSocketsServer webSocket(81);

// ================= Bot State =================
volatile char currentCmd = 'S';
String currentMood = "IDLE";
unsigned long lastCmdTime = 0;
const unsigned long AUTO_STOP_MS = 2000;

unsigned long lastEyeTick = 0;
int eyeOffsetX = 0;
int eyeOffsetY = 0;
bool isBlinking = false;
unsigned long blinkUntil = 0;

// ================= Web UI (Car Control + Voice TTS) =================
static const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=1.0, user-scalable=no">
  <title>Wemos Bot Deck</title>
  <style>
    body {
      margin: 0; padding: 16px; background: #090d16; color: #e2e8f0;
      font-family: system-ui, sans-serif; display: flex; justify-content: center;
    }
    .card {
      width: 100%; max-width: 420px; background: #111827;
      border: 1px solid #1e293b; border-radius: 16px; padding: 16px;
    }
    h2 { margin: 0 0 8px; color: #22d3ee; font-size: 20px; }
    .status { font-size: 13px; color: #94a3b8; margin-bottom: 12px; }
    .grid { display: grid; grid-template-columns: repeat(3, 1fr); gap: 10px; margin-bottom: 14px; }
    button {
      border: 0; border-radius: 12px; padding: 16px 8px; font-weight: 700;
      font-size: 14px; cursor: pointer; color: #090d16; background: #22d3ee;
    }
    button.stop { background: #f43f5e; color: #fff; }
    button.voice { background: #a855f7; color: #fff; }
    button:active { transform: scale(0.96); }
    .row { display: flex; gap: 8px; }
    input {
      flex: 1; padding: 12px; border-radius: 10px; border: 1px solid #334155;
      background: #0b1220; color: #fff; font-size: 14px;
    }
  </style>
</head>
<body>
  <div class="card">
    <h2>WEMOS D1 MINI PRO BOT</h2>
    <div id="status" class="status">Connecting...</div>

    <div class="grid">
      <div></div>
      <button data-cmd="F">FWD</button>
      <div></div>
      <button data-cmd="L">LEFT</button>
      <button class="stop" data-cmd="S">STOP</button>
      <button data-cmd="R">RIGHT</button>
      <div></div>
      <button data-cmd="B">BACK</button>
      <div></div>
    </div>

    <div class="row" style="margin-bottom:10px;">
      <input id="sayInput" type="text" placeholder="Type something for bot to say...">
      <button class="voice" onclick="speakText()">SPEAK</button>
    </div>

    <div class="grid" style="grid-template-columns: repeat(2, 1fr);">
      <button class="voice" onclick="sayPreset('Hello! I am ready.')">Greeting</button>
      <button class="voice" onclick="sayPreset('Moving forward now!')">Announce</button>
    </div>
  </div>

  <script>
    let ws, holdTimer = null;
    const statusEl = document.getElementById('status');

    function connect() {
      const host = location.hostname || '192.168.4.1';
      ws = new WebSocket('ws://' + host + ':81/');
      ws.onopen = () => statusEl.textContent = 'Connected to Hotspot (192.168.4.1)';
      ws.onclose = () => {
        statusEl.textContent = 'Disconnected - reconnecting...';
        setTimeout(connect, 1200);
      };
    }

    function sendCmd(c) {
      if (ws && ws.readyState === WebSocket.OPEN) ws.send(c);
    }

    function speak(text) {
      if (!text) return;
      if ('speechSynthesis' in window) {
        window.speechSynthesis.cancel();
        const u = new SpeechSynthesisUtterance(text);
        u.rate = 1.0;
        u.pitch = 1.15;
        window.speechSynthesis.speak(u);
      }
      if (ws && ws.readyState === WebSocket.OPEN) {
        ws.send('T:' + text);
      }
    }

    function speakText() {
      const inp = document.getElementById('sayInput');
      speak(inp.value.trim());
    }

    function sayPreset(txt) {
      speak(txt);
    }

    document.querySelectorAll('button[data-cmd]').forEach(btn => {
      const cmd = btn.dataset.cmd;
      const start = (e) => {
        e.preventDefault();
        sendCmd(cmd);
        if (cmd !== 'S') {
          clearInterval(holdTimer);
          holdTimer = setInterval(() => sendCmd(cmd), 300);
        }
      };
      const stop = (e) => {
        e.preventDefault();
        clearInterval(holdTimer);
        if (cmd !== 'S') sendCmd('S');
      };
      btn.addEventListener('pointerdown', start);
      btn.addEventListener('pointerup', stop);
      btn.addEventListener('pointerleave', stop);
      btn.addEventListener('pointercancel', stop);
    });

    connect();
  </script>
</body>
</html>
)rawliteral";

// ================= Motor Control =================
void setMotors(uint8_t l1, uint8_t l2, uint8_t r1, uint8_t r2) {
  digitalWrite(L_IN1, l1);
  digitalWrite(L_IN2, l2);
  digitalWrite(R_IN1, r1);
  digitalWrite(R_IN2, r2);
}

void applyDrive(char cmd) {
  switch (cmd) {
    case 'F': setMotors(HIGH, LOW,  HIGH, LOW);  currentMood = "FWD";  eyeOffsetX = 0;  eyeOffsetY = -4; break;
    case 'B': setMotors(LOW,  HIGH, LOW,  HIGH); currentMood = "BACK"; eyeOffsetX = 0;  eyeOffsetY = 4;  break;
    case 'L': setMotors(LOW,  HIGH, HIGH, LOW);  currentMood = "LEFT"; eyeOffsetX = -8; eyeOffsetY = 0;  break;
    case 'R': setMotors(HIGH, LOW,  LOW,  HIGH); currentMood = "RGHT"; eyeOffsetX = 8;  eyeOffsetY = 0;  break;
    case 'S':
    default:  setMotors(LOW,  LOW,  LOW,  LOW);  currentMood = "IDLE"; eyeOffsetX = 0;  eyeOffsetY = 0;  break;
  }
}

// ================= Eye Animation =================
void updateEyes() {
#if USE_OLED
  unsigned long now = millis();
  if (now - lastEyeTick < 90) return;
  lastEyeTick = now;

  if (!isBlinking && random(0, 45) == 0) {
    isBlinking = true;
    blinkUntil = now + 160;
  }
  if (isBlinking && now > blinkUntil) {
    isBlinking = false;
  }

  display.clearDisplay();

  int leftEyeX  = 34 + eyeOffsetX;
  int rightEyeX = 94 + eyeOffsetX;
  int eyeY      = 32 + eyeOffsetY;

  if (isBlinking) {
    display.fillRect(leftEyeX - 16, eyeY - 2, 32, 4, SSD1306_WHITE);
    display.fillRect(rightEyeX - 16, eyeY - 2, 32, 4, SSD1306_WHITE);
  } else {
    display.fillRoundRect(leftEyeX - 18, eyeY - 16, 36, 32, 10, SSD1306_WHITE);
    display.fillRoundRect(rightEyeX - 18, eyeY - 16, 36, 32, 10, SSD1306_WHITE);

    // Pupils
    int pupilShiftX = (currentCmd == 'L') ? -6 : (currentCmd == 'R') ? 6 : 0;
    int pupilShiftY = (currentCmd == 'F') ? -4 : (currentCmd == 'B') ? 4 : 0;
    display.fillCircle(leftEyeX + pupilShiftX, eyeY + pupilShiftY, 5, SSD1306_BLACK);
    display.fillCircle(rightEyeX + pupilShiftX, eyeY + pupilShiftY, 5, SSD1306_BLACK);
  }

  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(2, 2);
  display.print(currentMood);

  display.display();
#endif
}

// ================= WebSocket =================
void onWsEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  if (type == WStype_TEXT && length > 0) {
    String msg((char*)payload, length);
    if (msg.startsWith("T:")) {
      currentMood = "TALK";
      lastCmdTime = millis();
      Serial.println("[VOICE] " + msg.substring(2));
      return;
    }
    currentCmd = msg.charAt(0);
    lastCmdTime = millis();
    applyDrive(currentCmd);
    Serial.printf("[WS #%u] CMD: %c\n", num, currentCmd);
    webSocket.broadcastTXT((uint8_t*)&currentCmd, 1);
  } else if (type == WStype_DISCONNECTED) {
    currentCmd = 'S';
    applyDrive('S');
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(L_IN1, OUTPUT); pinMode(L_IN2, OUTPUT);
  pinMode(R_IN1, OUTPUT); pinMode(R_IN2, OUTPUT);
  applyDrive('S');

#if USE_OLED
  Wire.begin(D2, D1);
  if (display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    display.clearDisplay();
    display.display();
  }
#endif

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.print("AP IP: ");
  Serial.println(WiFi.softAPIP());

  server.on("/", []() {
    server.send_P(200, "text/html", INDEX_HTML);
  });
  server.begin();

  webSocket.begin();
  webSocket.onEvent(onWsEvent);
  lastCmdTime = millis();
}

void loop() {
  server.handleClient();
  webSocket.loop();

  if (currentCmd != 'S' && (millis() - lastCmdTime > AUTO_STOP_MS)) {
    currentCmd = 'S';
    applyDrive('S');
  }

  updateEyes();
}
