// ============================================================
// Sistema IoT de Deteccao de Quedas para Idosos (ODS 3)
// ESP32 DevKit V1 + MPU6050 + LED + buzzer + botao
// Comunicacao: Wi-Fi + MQTT sobre TCP/IP (broker.hivemq.com:1883)
//
// SIMULACAO_WOKWI = 1 -> Wi-Fi virtual "Wokwi-GUEST" (sem senha)
// SIMULACAO_WOKWI = 0 -> hardware real: preencha WIFI_SSID/WIFI_PASSWORD
// (a versao pronta para colar no Wokwi e gerada por tools/sync_wokwi.py)
// ============================================================
#define SIMULACAO_WOKWI 1

#include <WiFi.h>
#include <PubSubClient.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <Wire.h>
#include <sys/time.h>
// ---- deteccao_queda.h (incorporado) ----
// ============================================================
// Logica de deteccao de queda (sem dependencias de hardware).
// Pode ser compilada no PC (g++) para testes: tools/teste_deteccao.cpp
// ============================================================
#include <math.h>

// Parametros de deteccao
const float         LIMIAR_QUEDA_LIVRE  = 0.5f;  // g   : SVM abaixo disso = queda livre
const float         LIMIAR_IMPACTO      = 1.5f;  // g   : SVM acima disso = impacto
const unsigned long DURACAO_QUEDA_MIN   = 100;   // ms  : tempo minimo de queda livre
const unsigned long JANELA_IMPACTO      = 500;   // ms  : tempo maximo ate o impacto
const float         LIMIAR_INCLINACAO   = 0.5f;  // |cos(theta)| < 0.5 => angulo > 60 graus
const unsigned long DURACAO_INCLINACAO  = 200;   // ms  : inclinacao sustentada

enum ResultadoDeteccao { NENHUM = 0, QUEDA_IMPACTO = 1, QUEDA_INCLINACAO = 2 };

class DetectorQueda {
 public:
  // Chamar a cada amostra. Retorna o tipo de queda detectada (ou NENHUM).
  ResultadoDeteccao atualizar(float ax, float ay, float az, unsigned long agora) {
    float svm = sqrtf(ax * ax + ay * ay + az * az);
    svmMax_ = svm > svmMax_ ? svm : svmMax_;

    // ---- Metodo 1: queda livre seguida de impacto ----
    switch (fase_) {
      case LIVRE_OCIOSO:
        if (svm < LIMIAR_QUEDA_LIVRE) { fase_ = EM_QUEDA_LIVRE; inicio_ = agora; svmMax_ = svm; }
        break;
      case EM_QUEDA_LIVRE:
        if (svm >= LIMIAR_QUEDA_LIVRE) {
          if (agora - inicio_ >= DURACAO_QUEDA_MIN) { fase_ = AGUARDA_IMPACTO; inicio_ = agora; svmMax_ = svm; }
          else fase_ = LIVRE_OCIOSO;  // queda livre curta demais: descarta
        }
        break;
      case AGUARDA_IMPACTO:
        if (svm >= LIMIAR_IMPACTO) { fase_ = LIVRE_OCIOSO; return QUEDA_IMPACTO; }
        if (agora - inicio_ > JANELA_IMPACTO) fase_ = LIVRE_OCIOSO;
        break;
    }

    // ---- Metodo 2: inclinacao sustentada (usado na demonstracao do Wokwi) ----
    float cosTheta = (svm > 0.5f) ? (az / svm) : 1.0f;
    if (fabsf(cosTheta) < LIMIAR_INCLINACAO) {
      if (!inclinado_) { inclinado_ = true; inicioIncl_ = agora; }
      else if (agora - inicioIncl_ >= DURACAO_INCLINACAO) { inclinado_ = false; return QUEDA_INCLINACAO; }
    } else {
      inclinado_ = false;
    }
    return NENHUM;
  }

  float svmMax() const { return svmMax_; }
  void reiniciar() { fase_ = LIVRE_OCIOSO; inclinado_ = false; }

 private:
  enum Fase { LIVRE_OCIOSO, EM_QUEDA_LIVRE, AGUARDA_IMPACTO };
  Fase fase_ = LIVRE_OCIOSO;
  unsigned long inicio_ = 0, inicioIncl_ = 0;
  bool inclinado_ = false;
  float svmMax_ = 0;
};


#if SIMULACAO_WOKWI
const char* WIFI_SSID     = "Wokwi-GUEST";
const char* WIFI_PASSWORD = "";
#else
const char* WIFI_SSID     = "SEU_WIFI";
const char* WIFI_PASSWORD = "SUA_SENHA";
#endif

// ---------- MQTT ----------
const char* MQTT_BROKER   = "broker.hivemq.com";
const int   MQTT_PORT     = 1883;
const char* DEVICE_ID     = "esp32-queda-01";
const char* TOPIC_TELEM   = "upm/ods3/queda-idosos/telemetria";  // QoS 0, 1 Hz
const char* TOPIC_EVENTO  = "upm/ods3/queda-idosos/evento";      // retain, so na queda
const char* TOPIC_STATUS  = "upm/ods3/queda-idosos/status";      // retain + LWT
const char* TOPIC_COMANDO = "upm/ods3/queda-idosos/comando";     // painel -> dispositivo
const char* TOPIC_ACK     = "upm/ods3/queda-idosos/ack";         // confirmacao de comando

// ---------- Pinos ----------
#define LED_PIN     2
#define BUZZER_PIN  4
#define BUTTON_PIN  5

const unsigned long INTERVALO_TELEM = 1000;  // 1 Hz

WiFiClient espClient;
PubSubClient mqtt(espClient);
Adafruit_MPU6050 mpu;
DetectorQueda detector;

bool alarmeAtivo = false;
bool modoManual  = false;   // true: comandos led_on/buzzer_on mandam nos atuadores
bool ledManual = false, buzzerManual = false;
bool ntpOk = false;
unsigned long ultimaTelem = 0, ultimoSerial = 0;

// Hora UTC em milissegundos (epoch). 0 se o NTP ainda nao sincronizou.
long long agoraEpochMs() {
  if (!ntpOk) return 0;
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return (long long)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
}

void aplicarAtuadores() {
  bool led    = modoManual ? ledManual    : alarmeAtivo;
  bool buzzer = modoManual ? buzzerManual : alarmeAtivo;
  digitalWrite(LED_PIN, led ? HIGH : LOW);
  digitalWrite(BUZZER_PIN, buzzer ? HIGH : LOW);
}

void publicarAck(const char* cmd, long long tsMs) {
  char buf[200];
  snprintf(buf, sizeof(buf),
           "{\"device_id\":\"%s\",\"cmd\":\"%s\",\"ts_ms\":%lld,\"led\":%d,\"buzzer\":%d,\"alarme\":%d}",
           DEVICE_ID, cmd, tsMs, digitalRead(LED_PIN), digitalRead(BUZZER_PIN), alarmeAtivo ? 1 : 0);
  mqtt.publish(TOPIC_ACK, buf);
}

void callbackMQTT(char* topic, byte* payload, unsigned int length) {
  char msg[32];
  unsigned int n = length < sizeof(msg) - 1 ? length : sizeof(msg) - 1;
  memcpy(msg, payload, n); msg[n] = 0;
  Serial.printf("MQTT RX [%s]: %s\n", topic, msg);
  if (strcmp(topic, TOPIC_COMANDO) != 0) return;

  if      (!strcmp(msg, "silenciar"))  { alarmeAtivo = false; modoManual = false; detector.reiniciar(); }
  else if (!strcmp(msg, "led_on"))     { modoManual = true; ledManual = true; }
  else if (!strcmp(msg, "led_off"))    { modoManual = true; ledManual = false; }
  else if (!strcmp(msg, "buzzer_on"))  { modoManual = true; buzzerManual = true; }
  else if (!strcmp(msg, "buzzer_off")) { modoManual = true; buzzerManual = false; }
  else if (!strcmp(msg, "auto"))       { modoManual = false; }
  else if (!strcmp(msg, "ping"))       { /* so confirma (calibracao de relogio) */ }
  else return;                         // comando desconhecido: ignora

  aplicarAtuadores();
  publicarAck(msg, agoraEpochMs());   // ts_ms = instante em que a acao foi executada
}

void conectarWiFi() {
  Serial.print("Conectando ao Wi-Fi");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) { delay(500); Serial.print("."); }
  Serial.print("\nWi-Fi conectado. IP: "); Serial.println(WiFi.localIP());
}

void sincronizarNTP() {
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  Serial.print("Sincronizando NTP");
  for (int i = 0; i < 40 && time(nullptr) < 1700000000; i++) { delay(250); Serial.print("."); }
  ntpOk = time(nullptr) >= 1700000000;
  Serial.println(ntpOk ? " ok" : " FALHOU (ts_ms = 0)");
}

void conectarMQTT() {
  while (!mqtt.connected()) {
    Serial.print("Conectando ao MQTT...");
    String clientId = "ESP32-Queda-" + String((uint32_t)esp_random(), HEX);
    // Last Will: o broker publica "offline" (retain, QoS 1) se a conexao cair
    if (mqtt.connect(clientId.c_str(), nullptr, nullptr, TOPIC_STATUS, 1, true, "offline")) {
      Serial.println(" conectado.");
      mqtt.publish(TOPIC_STATUS, "online", true);
      mqtt.subscribe(TOPIC_COMANDO, 1);
    } else {
      Serial.printf(" falha (rc=%d). Tentando em 2s...\n", mqtt.state());
      delay(2000);
    }
  }
}

void publicarTelemetria(float svm, float ax, float ay, float az) {
  char buf[256];
  snprintf(buf, sizeof(buf),
           "{\"device_id\":\"%s\",\"svm\":%.2f,\"ax\":%.2f,\"ay\":%.2f,\"az\":%.2f,"
           "\"estado\":\"%s\",\"rssi\":%d,\"ts_ms\":%lld}",
           DEVICE_ID, svm, ax, ay, az, alarmeAtivo ? "queda" : "normal", WiFi.RSSI(), agoraEpochMs());
  mqtt.publish(TOPIC_TELEM, buf);  // QoS 0
}

void publicarEvento(float svmMax, const char* metodo, long long tsMs) {
  char buf[256];
  snprintf(buf, sizeof(buf),
           "{\"device_id\":\"%s\",\"tipo\":\"queda\",\"metodo\":\"%s\",\"svm_max\":%.2f,\"ts_ms\":%lld,\"local\":\"sala\"}",
           DEVICE_ID, metodo, svmMax, tsMs);
  mqtt.publish(TOPIC_EVENTO, buf, true);  // retain
  Serial.println("Evento de queda publicado via MQTT.");
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  aplicarAtuadores();

  if (!mpu.begin()) {
    Serial.println("Falha ao iniciar MPU6050. Verifique as conexoes I2C.");
    while (true) delay(10);
  }
  mpu.setAccelerometerRange(MPU6050_RANGE_8_G);
  mpu.setGyroRange(MPU6050_RANGE_500_DEG);
  mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  Serial.println("MPU6050 inicializado com sucesso.");

  conectarWiFi();
  sincronizarNTP();
  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setCallback(callbackMQTT);
  mqtt.setBufferSize(1024);
  mqtt.setKeepAlive(30);
}

void loop() {
  if (!mqtt.connected()) conectarMQTT();
  mqtt.loop();

  // Botao fisico: silenciar alarme
  if (digitalRead(BUTTON_PIN) == LOW) {
    alarmeAtivo = false; modoManual = false; detector.reiniciar();
    aplicarAtuadores();
    Serial.println("Alarme silenciado pelo botao.");
    delay(300);
  }

  sensors_event_t a, g, temp;
  mpu.getEvent(&a, &g, &temp);
  float ax = a.acceleration.x / 9.81f, ay = a.acceleration.y / 9.81f, az = a.acceleration.z / 9.81f;
  float svm = sqrtf(ax * ax + ay * ay + az * az);
  unsigned long agora = millis();

  if (!alarmeAtivo) {
    ResultadoDeteccao r = detector.atualizar(ax, ay, az, agora);
    if (r != NENHUM) {
      long long ts = agoraEpochMs();           // instante da deteccao (base da latencia do sensor)
      alarmeAtivo = true;
      aplicarAtuadores();
      publicarEvento(detector.svmMax() > svm ? detector.svmMax() : svm,
                     r == QUEDA_IMPACTO ? "impacto" : "inclinacao", ts);
      Serial.println(r == QUEDA_IMPACTO ? "!!! QUEDA DETECTADA (impacto) !!!"
                                        : "!!! QUEDA DETECTADA (inclinacao) !!!");
    }
  }

  if (agora - ultimaTelem >= INTERVALO_TELEM) {
    ultimaTelem = agora;
    publicarTelemetria(svm, ax, ay, az);
    if (agora - ultimoSerial >= 5000) {
      ultimoSerial = agora;
      Serial.printf("SVM=%.2f g  ax=%.2f ay=%.2f az=%.2f  estado=%s\n",
                    svm, ax, ay, az, alarmeAtivo ? "queda" : "normal");
    }
  }
  delay(20);  // ~50 Hz
}
