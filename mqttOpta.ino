#include <Arduino.h>
#include <Ethernet.h>
#include <opta_info.h>
#include <MQTT.h>
#include <OptaBlue.h>


using namespace Opta;
String mqttpre = "bahn";

OptaBoardInfo *info;
OptaBoardInfo *boardInfo();

IPAddress ipaddress(192,168,5,77);
IPAddress dnsserver(192,168,5,4);
IPAddress ipgateway(192,168,5,1);
IPAddress ipnetmask(255, 255, 255, 0);
IPAddress mqttbroker(192,168,5,4);

int relays[] = { RELAY1, RELAY2, RELAY3, RELAY4 };
int leds[] = { LED_D0, LED_D1, LED_D2, LED_D3 };
int analogin[] = { A0, A1, A2, A3, A4, A5, A6, A7 };
int analogin_prev[] = { -1, -1, -1, -1, -1, -1, -1, -1 };
int digitalin_prev[OPTA_DIGITAL_IN_NUM * OPTA_CONTROLLER_MAX_EXPANSION_NUM];

EthernetClient net;
MQTTClient mqttclient;
int mqttconnectcounter = 0;
unsigned long lastMillis = 0;


void setRelay(int module, int relay, bool state);
void publishRelay(int module, int relay, bool state);

void messageReceived(String &topic, String &payload) {
  Serial.println("incoming: " + topic + " - " + payload);

  if (topic.startsWith(mqttpre + "/control/output")) {
    int ind = topic.lastIndexOf("/");
    int module = topic.substring(ind - 1, ind).toInt();
    int channel = topic.substring(ind + 1, ind + 2).toInt();

    Serial.print("Module: ");
    Serial.print(module);
    Serial.print(" Kanal: ");
    Serial.println(channel);

    if (payload == "1" || payload == "on" || payload == "true") {
      setRelay(module, channel, 1);
    } else {
      setRelay(module, channel, 0);
    }
  }
}

void connect() {
  //int retry = 0;
  Serial.print("connecting... ");
  while (!mqttclient.connected()) {
    net.stop();
    delay(100);
    mqttclient.disconnect();
    delay(100);
    char t[50];
    char s[50];
    String(mqttpre + "/opta/state").toCharArray(t, 50);
    String("offline").toCharArray(s, 50);
    mqttclient.setWill(t, s, true, 0);
    mqttclient.connect("opta");
    mqttclient.publish(String(mqttpre + "/opta/state"), String("online"), true, 0);

    Serial.print(".");
    delay(800);
  }

  Serial.println("\nconnected!");

  // Subscribe für die internen Ausgänge
  for (int j = 1; j <= 4; j++) {
    String topic = mqttpre + "/control/output/0/" + String(j);
    mqttclient.subscribe(topic);
    Serial.println("Subscribing to: " + topic);
  }
  // Publish der internen Ausgänge
  for (int j = 0; j < 4; j++) {
    publishRelay(0, j);
  }

  // Erweiterungsmodule bearbeiten
  for (int i = 0; i < OPTA_CONTROLLER_MAX_EXPANSION_NUM; i++) {
    DigitalMechExpansion mechExp = OptaController.getExpansion(i);
    DigitalStSolidExpansion stsolidExp = OptaController.getExpansion(i);
    String type = "";
    if (stsolidExp) {
      type = "stsolid";
    }
    if (mechExp) {
      type = "mechExp";
    }
    // Publish der Module
    mqttclient.publish(String(mqttpre + "/opta/state/expansion/" + String(i)), type, true, 0);

    // Subscribe für die Ausgänge der Zusatzmodule
    for (int j = 1; j <= OPTA_DIGITAL_IN_NUM; j++) {
      if (stsolidExp || mechExp) {
        String topic = mqttpre + "/control/output/" + String(i + 1) + "/" + String(j);
        mqttclient.subscribe(topic);
        Serial.println("Subscribing to: " + topic);
      }
    }

    //Status der Ausgänge senden
    for (int j = 1; j <= OPTA_DIGITAL_OUT_NUM; j++) {
      if (stsolidExp || mechExp) {
        publishRelay(i + 1, j);
      }
    }
  }
}

void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
  pinMode(LED_BUILTIN, OUTPUT);
  for (int i = 0; i < sizeof(relays) / sizeof(int); i++) {
    pinMode(relays[i], OUTPUT);
  }
  for (int i = 0; i < sizeof(leds) / sizeof(int); i++) {
    pinMode(leds[i], OUTPUT);
  }
  for (int i = 0; i < sizeof(digitalin_prev) / sizeof(int); i++) {
    digitalin_prev[i] = -1;
  }
  digitalWrite(LED_BUILTIN, LOW);
  info = boardInfo();
  if (info->magic = 0xB5) {
    if (Ethernet.begin(info->mac_address, ipaddress, dnsserver, ipgateway, ipnetmask)) {
      Serial.println("Ethernet Port erfolgreich initialsiert");
    }
    mqttclient.begin(mqttbroker, net);
    mqttclient.onMessage(messageReceived);

  } else {
    while (1) {
      Serial.println("MAC-Adresse kann nicht ermittelt werden");
    }
  }
  OptaController.begin();
}

void loop() {
  mqttclient.loop();
  OptaController.update();

  if (!mqttclient.connected()) {
    digitalWrite(LED_BUILTIN, LOW);
    connect();
  } else {
    digitalWrite(LED_BUILTIN, HIGH);

    // Lesen der analogen Eingänge
    if (millis() - lastMillis > 100) {
      lastMillis = millis();
      for (int i = 0; i < sizeof(analogin) / sizeof(int); i++) {

        int val = analogRead(analogin[i]);
        if (val != analogin_prev[i]) {
          analogin_prev[i] = val;
          String t;
          t = mqttpre + "/input/0/" + String(i + 1);
          mqttclient.publish(t, String(val), true, 0);
        }
      }
    }

    //Zusatzmodule verarbeiten
    for (int i = 0; i < OPTA_CONTROLLER_MAX_EXPANSION_NUM; i++) {
      DigitalMechExpansion mechExp = OptaController.getExpansion(i);
      DigitalStSolidExpansion stsolidExp = OptaController.getExpansion(i);

      if (stsolidExp) {
        stsolidExp.updateDigitalInputs();

        // Über die Eingänge laufen und Wert abfragen
        for (int k = 0; k < OPTA_DIGITAL_IN_NUM; k++) {
          int val = stsolidExp.digitalRead(k, false);

          // Wenn sich der Wert geändert hat, dann auf den Broker schicken
          if (val != digitalin_prev[i * OPTA_DIGITAL_IN_NUM + k]) {
            String t;
            t = mqttpre + "/input/" + String(i + 1) + String("/") + String(k + 1);
            mqttclient.publish(t, String(val), true, 0);
            digitalin_prev[i * OPTA_DIGITAL_IN_NUM + k] = val;
          }
        }
      }

      if (mechExp) {
        mechExp.updateDigitalInputs();

        // Über die Eingänge laufen und Wert abfragen
        for (int k = 0; k < OPTA_DIGITAL_IN_NUM; k++) {
          int val = mechExp.digitalRead(k, false);

          // Wenn sich der Wert geändert hat, dann auf den Broker schicken
          if (val != digitalin_prev[i * OPTA_DIGITAL_IN_NUM + k]) {
            String t;
            t = mqttpre + "/input/" + String(i + 1) + String("/") + String(k + 1);
            mqttclient.publish(t, String(val), true, 0);
            digitalin_prev[i * OPTA_DIGITAL_IN_NUM + k] = val;
          }
        }
      }
    }
  }
}

void setRelay(int module, int relay, bool state) {
  if (module == 0 && relay > 0 && relay <= sizeof(relays) / sizeof(int)) {
    digitalWrite(relays[relay - 1], state);
    digitalWrite(leds[relay - 1], state);
  } else if (module > 0 && module < OPTA_CONTROLLER_MAX_EXPANSION_NUM + 1) {
    DigitalMechExpansion mechExp = OptaController.getExpansion(module - 1);
    DigitalStSolidExpansion stsolidExp = OptaController.getExpansion(module - 1);

    if (mechExp) {
      if (state) {
        mechExp.digitalWrite(relay - 1, HIGH);
      } else {
        mechExp.digitalWrite(relay - 1, LOW);
      }
      mechExp.updateDigitalOutputs();
    }
    if (stsolidExp) {
      if (state) {
        stsolidExp.digitalWrite(relay - 1, HIGH);
      } else {
        stsolidExp.digitalWrite(relay - 1, LOW);
      }
      stsolidExp.updateDigitalOutputs();
    }
  }
  publishRelay(module, relay);
}

void publishRelay(int module, int relay) {
  Serial.println(module + "\t" + relay);
  if (module == 0 && relay > 0 && relay <= sizeof(relays) / sizeof(int)) {
    mqttclient.publish(String(mqttpre + "/output/" + String(module) + "/" + String(relay)), String(digitalRead(relays[relay - 1])), true, 0);
  } else if (module > 0 && module < OPTA_CONTROLLER_MAX_EXPANSION_NUM + 1) {
    DigitalMechExpansion mechExp = OptaController.getExpansion(module - 1);
    DigitalStSolidExpansion stsolidExp = OptaController.getExpansion(module - 1);
    PinStatus p;
    if (stsolidExp)
      p = stsolidExp.digitalOutRead(relay - 1);

    if (mechExp)
      p = mechExp.digitalOutRead(relay - 1);

    mqttclient.publish(String(mqttpre + "/output/" + String(module) + "/" + String(relay)), String(p), true, 0);
  }
}
