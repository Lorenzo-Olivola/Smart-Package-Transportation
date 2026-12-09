#include <Arduino.h>
#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClient.h>

// >>> MODIFICA 1: modifica wifikeys.h (stessa cartella dello sketch) con ssid, password, BROKER_IP, BROKER_PORT (il file e' nel .gitignore)
#include "wifikeys.h"
#include "Dropper.h"

#include <esp_log.h>

#define TAG "MAIN"

// >>> MODIFICA 2: numero del tuo pickup point (0 o 1). Deve coincidere con PICKUP_POINT_N piu' sotto
// #define PICKUP_POINT_N_STR "0"
#define PICKUP_POINT_N_STR         "1"
// >>> MODIFICA 3 (opzionale): prefisso dei topic MQTT. Se lo cambi, cambialo uguale anche nei nodi di Node-RED
#define PUBLISH_BASE               "sm_iot_lab/pickup_point/"
#define LEFT_DROPPER_POSITION_STR  "0"
#define RIGHT_DROPPER_POSITION_STR "1"

// static const int PICKUP_POINT_N = 0;
// >>> MODIFICA 2 (continua): stesso numero di PICKUP_POINT_N_STR, ma come intero
static const int PICKUP_POINT_N = 1;

static const int LEFT_DROPPER_POSITION = 0;
static const int RIGHT_DROPPER_POSITION = 1;

// >>> MODIFICA 4: pin del TUO cablaggio (servo, sensore IR, LED rosso/giallo/verde) per box sinistra e destra
static const int leftServoPin = 19;
static const int leftIrPin = 18;
static const int leftRedLedPin = 21;
static const int leftYellowLedPin = 22;
static const int leftGreenLedPin = 23;

static const int rightServoPin = 26;
static const int rightIrPin = 27;
static const int rightRedLedPin = 25;
static const int rightYellowLedPin = 33;
static const int rightGreenLedPin = 32;

static const int WAIT_TIME_BEFORE_RECONNECT = 1000;

static const char* release_request_cube_left_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" LEFT_DROPPER_POSITION_STR "/release/request";
static const char* release_response_cube_left_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" LEFT_DROPPER_POSITION_STR "/release/response";

static const char* release_request_cube_right_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" RIGHT_DROPPER_POSITION_STR "/release/request";
static const char* release_response_cube_right_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" RIGHT_DROPPER_POSITION_STR "/release/response";

// Inserimento INDIPENDENTE per ogni box: si sceglie la box dal topic
static const char* insert_request_cube_left_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" LEFT_DROPPER_POSITION_STR "/insert/request";
static const char* insert_response_cube_left_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" LEFT_DROPPER_POSITION_STR "/insert/response";

static const char* insert_request_cube_right_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" RIGHT_DROPPER_POSITION_STR "/insert/request";
static const char* insert_response_cube_right_topic =
    PUBLISH_BASE PICKUP_POINT_N_STR "/cube/" RIGHT_DROPPER_POSITION_STR "/insert/response";

// Topic generico originale: sceglie da solo la prima box libera (lasciato per compatibilita')
static const char* insert_request_cube_topic = PUBLISH_BASE PICKUP_POINT_N_STR "/cube/insert/request";
static const char* insert_response_cube_topic = PUBLISH_BASE PICKUP_POINT_N_STR "/cube/insert/response";

Dropper leftDropper;
Dropper rightDropper;

WiFiClient client;
PubSubClient mqttClient(client);

// Gestisce una richiesta di inserimento su UNA box specifica, senza guardare l'altra.
// Risposta JSON: {"pickupPointN":1,"cubeDropperN":0,"cubeId":"...","status":"inserted"|"error"|"full"}
static void handle_insert_request(
    Dropper& dropper, int position, const char* responseTopic, byte* payload, unsigned int length
) {
  StaticJsonDocument<300> doc;
  doc["pickupPointN"] = PICKUP_POINT_N;
  doc["cubeDropperN"] = position;

  // copia sicura del payload (non e' terminato da '\0'), max 36 caratteri come un UUID
  char cubeId[37];
  size_t n = length < sizeof(cubeId) - 1 ? length : sizeof(cubeId) - 1;
  memcpy(cubeId, payload, n);
  cubeId[n] = '\0';
  doc["cubeId"] = cubeId;

  if (dropper.hasCube()) {
    ESP_LOGE(TAG, "Dropper %d is already full!", position);
    doc["status"] = "full";
  } else {
    // attende l'inserimento del cubo davanti al sensore IR (fino a ~75 s)
    bool inserted = dropper.cubeInsertionRequest();
    if (inserted) {
      ESP_LOGD(TAG, "Cube inserted in dropper %d", position);
    } else {
      ESP_LOGD(TAG, "Cube NOT inserted in dropper %d", position);
    }
    doc["status"] = inserted ? "inserted" : "error";
  }

  char out[300];
  size_t len = serializeJson(doc, out, sizeof(out));
  mqttClient.publish(responseTopic, (const uint8_t*)out, len);
}

void on_mqtt_message_received(char* topic, byte* payload, unsigned int length) {
  ESP_LOGD(TAG, "Message arrived in topic: %s, length %d", topic, length);

  if (strcmp(topic, insert_request_cube_left_topic) == 0) {
    handle_insert_request(leftDropper, LEFT_DROPPER_POSITION, insert_response_cube_left_topic, payload, length);
    return;
  }

  if (strcmp(topic, insert_request_cube_right_topic) == 0) {
    handle_insert_request(rightDropper, RIGHT_DROPPER_POSITION, insert_response_cube_right_topic, payload, length);
    return;
  }

  if (strcmp(topic, release_request_cube_left_topic) == 0) {
    if (!leftDropper.hasCube()) {
      ESP_LOGE(TAG, "Requested cube dropper 0: no cube detected by IR sensor!");
      return;
    }
    StaticJsonDocument<200> doc;
    doc["pickupPointN"] = PICKUP_POINT_N;
    doc["cubeDropperN"] = LEFT_DROPPER_POSITION;
    size_t doc_size = measureJson(doc);
    uint8_t* output = (uint8_t*)malloc(doc_size);
    serializeJson(doc, (void*)output, doc_size);

    leftDropper.releaseCube();
    ESP_LOGD(TAG, "Cube 0 has been released");
    mqttClient.publish(release_response_cube_left_topic, output, doc_size);
    free(output);
    return;
  }

  if (strcmp(topic, release_request_cube_right_topic) == 0) {
    if (!rightDropper.hasCube()) {
      ESP_LOGE(TAG, "Requested cube dropper 1: no cube detected by IR sensor!");
      return;
    }
    rightDropper.releaseCube();
    ESP_LOGD(TAG, "Cube 1 has been released");

    StaticJsonDocument<200> doc;
    doc["pickupPointN"] = PICKUP_POINT_N;
    doc["cubeDropperN"] = RIGHT_DROPPER_POSITION;
    size_t doc_size = measureJson(doc);
    uint8_t* output = (uint8_t*)malloc(doc_size);
    serializeJson(doc, (void*)output, doc_size);

    mqttClient.publish(release_response_cube_right_topic, output, doc_size);
    free(output);
    return;
  }

  if (strcmp(topic, insert_request_cube_topic) == 0) {
    StaticJsonDocument<300> doc;
    size_t doc_size;
    uint8_t* output;
    doc["pickupPointN"] = PICKUP_POINT_N;
    char arr[37];
    strncpy(arr, (char*)payload, sizeof(arr));
    arr[sizeof(arr) - 1] = '\0';
    doc["cubeId"] = arr;

    if (leftDropper.isEmpty()) {
      doc["cubeDropperN"] = LEFT_DROPPER_POSITION;
      // wait for cube to be inserted
      bool inserted = leftDropper.cubeInsertionRequest();
      if (inserted) {
        ESP_LOGD(TAG, "Cube has been inserted in left dropper");
        doc["status"] = "inserted";
      } else {
        ESP_LOGD(TAG, "Cube could NOT be inserted in left dropper");
        doc["status"] = "error";
      }

      doc_size = measureJson(doc);
      output = (uint8_t*)malloc(doc_size);
      serializeJson(doc, (void*)output, doc_size);

      bool sent = mqttClient.publish(insert_response_cube_topic, output, doc_size);
      free(output);

      return;
    }

    if (rightDropper.isEmpty()) {
      doc["cubeDropperN"] = RIGHT_DROPPER_POSITION;
      // wait for cube to be inserted
      bool inserted = rightDropper.cubeInsertionRequest();
      if (inserted) {
        ESP_LOGD(TAG, "Cube has been inserted in right dropper");
        doc["status"] = "inserted";
      } else {
        ESP_LOGD(TAG, "Cube could NOT be inserted in right dropper");
        doc["status"] = "error";
      }

      doc_size = measureJson(doc);
      output = (uint8_t*)malloc(doc_size);
      serializeJson(doc, (void*)output, doc_size);

      mqttClient.publish(insert_response_cube_topic, output, doc_size);
      free(output);

      return;
    }

    ESP_LOGE(TAG, "Cube Droppers are all already full!");

    doc["cubeDropperN"] = -1;
    doc["status"] = "all full";
    doc_size = measureJson(doc);
    output = (uint8_t*)malloc(doc_size);
    serializeJson(doc, (void*)output, doc_size);

    mqttClient.publish(insert_response_cube_topic, output, doc_size);
    free(output);
    return;
  }
}

void mqtt_connect() {
  while (!mqttClient.connected()) {
    ESP_LOGD(TAG, "Attempting MQTT connection");
    // >>> MODIFICA 5 (solo se il broker ha utente/password): usa connect(id, user, pass, willTopic, 2, true, "down")
    if (mqttClient.connect(
            "pickup-point-" PICKUP_POINT_N_STR, "sm_iot_lab/pickup_point/" PICKUP_POINT_N_STR "/status", 2, true, "down"
        )) {
      ESP_LOGD(TAG, "MQTT connection established");
      mqttClient.subscribe(release_request_cube_left_topic);
      mqttClient.subscribe(release_request_cube_right_topic);
      mqttClient.subscribe(insert_request_cube_left_topic);
      mqttClient.subscribe(insert_request_cube_right_topic);
      mqttClient.subscribe(insert_request_cube_topic);
      mqttClient.publish("sm_iot_lab/pickup_point/" PICKUP_POINT_N_STR "/status", "up", true);
    } else {
      ESP_LOGD(TAG, "MQTT connection failed. Try again in %d seconds", WAIT_TIME_BEFORE_RECONNECT / 1000);
      delay(WAIT_TIME_BEFORE_RECONNECT);
    }
  }
}

void setup() {
  Serial.begin(115200);

  pinMode(leftIrPin, INPUT);
  pinMode(leftRedLedPin, OUTPUT);
  pinMode(leftYellowLedPin, OUTPUT);
  pinMode(leftGreenLedPin, OUTPUT);
  leftDropper.init(LEFT_DROPPER_POSITION, leftServoPin, leftIrPin, leftRedLedPin, leftYellowLedPin, leftGreenLedPin);

  pinMode(rightIrPin, INPUT);
  pinMode(rightRedLedPin, OUTPUT);
  pinMode(rightYellowLedPin, OUTPUT);
  pinMode(rightGreenLedPin, OUTPUT);
  rightDropper.init(
      RIGHT_DROPPER_POSITION, rightServoPin, rightIrPin, rightRedLedPin, rightYellowLedPin, rightGreenLedPin
  );

  WiFi.mode(WIFI_STA);
  // >>> usa ssid e password definiti in wifikeys.h
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
  }

  // >>> usa BROKER_IP e BROKER_PORT definiti in wifikeys.h
  mqttClient.setServer(BROKER_IP, BROKER_PORT);
  mqttClient.setCallback(on_mqtt_message_received);
  // L'attesa del cubo blocca il loop fino a ~75 s: con il keepalive di default (15 s) il broker
  // chiuderebbe la connessione prima della risposta. 120 s evita la disconnessione.
  mqttClient.setKeepAlive(120);

  mqtt_connect();
}

void loop() {
  if (!mqttClient.connected()) {
    ESP_LOGD(TAG, "mqtt client disconnected");
    mqtt_connect();
  }
  mqttClient.loop();
}