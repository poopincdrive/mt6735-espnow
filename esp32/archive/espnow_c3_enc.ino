// ESP32-C3 ESP-NOW test node for MT6735 interoperability tests.
// Arduino-ESP32 core 2.0.10 (old esp_now callback signature).
// Commands over USB serial (115200):
//   b <text>   broadcast ESP-NOW payload
//   u <text>   unicast ESP-NOW payload to MT6735 wlan0 MAC 00:0a:f5:90:53:43
//   h          help
#define LOG_LOCAL_LEVEL ESP_LOG_VERBOSE
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <esp_log.h>
#include "esp_private/wifi.h"

static uint8_t g_channel = 3;

static const uint8_t MTK_MAC[6] = {0x00, 0x0a, 0xf5, 0x90, 0x53, 0x43};
static const uint8_t P2P_MAC[6] = {0x02, 0x0a, 0xf5, 0x90, 0x53, 0x43};
static const uint8_t BCAST_MAC[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

/* ESP-NOW CCMP test keys (16 bytes, ASCII). Must match MT6735 device tool. */
static const uint8_t PMK_KEY[16] = {
  'p','m','k','1','2','3','4','5','6','7','8','9','0','1','2','3'
};
static const uint8_t LMK_KEY[16] = {
  'l','m','k','1','2','3','4','5','6','7','8','9','0','1','2','3'
};
static bool g_mtkEncrypt = false;

static void printMac(const uint8_t *mac) {
  Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void onRecv(const uint8_t *mac, const uint8_t *data, int len) {
  Serial.print("ESPNOW_RX src=");
  printMac(mac);
  Serial.printf(" len=%d hex=", len);
  for (int i = 0; i < len; i++) {
    Serial.printf("%02x", data[i]);
  }
  Serial.print(" text=");
  for (int i = 0; i < len; i++) {
    char c = (char)data[i];
    Serial.print((c >= 32 && c < 127) ? c : '.');
  }
  Serial.println();
}

static void onSent(const uint8_t *mac, esp_now_send_status_t status) {
  Serial.print("ESPNOW_TX_CB dst=");
  printMac(mac);
  Serial.printf(" status=%s\n", status == ESP_NOW_SEND_SUCCESS ? "SUCCESS" : "FAIL");
}

static bool addPeerCfg(const uint8_t *mac, bool encrypt) {
  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = g_channel;
  peer.encrypt = encrypt;
  if (encrypt) memcpy(peer.lmk, LMK_KEY, 16);
  peer.ifidx = WIFI_IF_STA;
  esp_err_t err = esp_now_add_peer(&peer);
  if (err == ESP_OK) {
    Serial.print("PEER_ADD_OK ");
    printMac(mac);
    Serial.printf(" encrypt=%d\n", encrypt ? 1 : 0);
    return true;
  }
  if (err == ESP_ERR_ESPNOW_EXIST) {
    Serial.print("PEER_EXISTS ");
    printMac(mac);
    Serial.printf(" encrypt=%d\n", encrypt ? 1 : 0);
    return true;
  }
  Serial.printf("PEER_ADD_FAIL err=%d encrypt=%d mac=", (int)err, encrypt ? 1 : 0);
  printMac(mac);
  Serial.println();
  return false;
}

static bool addPeer(const uint8_t *mac) {
  return addPeerCfg(mac, false);
}

static void printMtkPeer(const char *tag) {
  esp_now_peer_info_t q;
  memset(&q, 0, sizeof(q));
  esp_err_t gerr = esp_now_get_peer(MTK_MAC, &q);
  Serial.printf("%s get_err=%d encrypt=%d lmk=", tag, (int)gerr, q.encrypt ? 1 : 0);
  for (int i = 0; i < 16; i++) Serial.printf("%02x", q.lmk[i]);
  Serial.println();
}

static bool setMtkEncrypt(bool enc) {
  esp_now_del_peer(MTK_MAC);
  bool ok = addPeerCfg(MTK_MAC, enc);
  g_mtkEncrypt = enc;
  Serial.printf("MTK_PEER_SET encrypt=%d ok=%d\n", enc ? 1 : 0, ok ? 1 : 0);
  printMtkPeer("MTK_PEER_INFO");
  return ok;
}

void setup() {
  Serial.begin(115200);
  delay(600);
  esp_log_level_set("*", ESP_LOG_VERBOSE);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_internal_set_log_level(WIFI_LOG_VERBOSE);
  esp_wifi_internal_set_log_mod(WIFI_LOG_MODULE_ALL, WIFI_LOG_SUBMODULE_ALL, true);
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_err_t ch = esp_wifi_set_channel(g_channel, WIFI_SECOND_CHAN_NONE);
  if (ch != ESP_OK) {
    Serial.printf("SET_CHANNEL_FAIL err=%d\n", (int)ch);
  }
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESPNOW_INIT_FAIL");
    return;
  }
  esp_now_register_recv_cb(onRecv);
  esp_now_register_send_cb(onSent);
  esp_err_t pmkerr = esp_now_set_pmk(PMK_KEY);
  Serial.printf("PMK_SET rc=%d\n", (int)pmkerr);

  uint8_t sta[6] = {0};
  esp_wifi_get_mac(WIFI_IF_STA, sta);
  Serial.print("ESPNOW_C3_READY mac=");
  printMac(sta);
  Serial.printf(" channel=%d\n", g_channel);

  addPeer(BCAST_MAC);
  addPeer(MTK_MAC);
  addPeer(P2P_MAC);
}

static bool addPeerOnChannel(const uint8_t *mac, uint8_t ch) {
  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = ch;
  peer.encrypt = false;
  peer.ifidx = WIFI_IF_STA;
  esp_err_t err = esp_now_add_peer(&peer);
  Serial.printf("PEER_ADD ch=%u mac=", ch);
  printMac(mac);
  Serial.printf(" err=%d\n", (int)err);
  return err == ESP_OK || err == ESP_ERR_ESPNOW_EXIST;
}

static void setChannel(int ch) {
  if (ch < 1 || ch > 14) {
    Serial.printf("CHANNEL_BAD %d\n", ch);
    return;
  }
  esp_now_del_peer(BCAST_MAC);
  esp_now_del_peer(MTK_MAC);
  esp_now_del_peer(P2P_MAC);
  g_channel = (uint8_t)ch;
  esp_err_t err = esp_wifi_set_channel(g_channel, WIFI_SECOND_CHAN_NONE);
  Serial.printf("CHANNEL_SET ch=%d rc=%d\n", g_channel, (int)err);
  addPeer(BCAST_MAC);
  if (g_mtkEncrypt) setMtkEncrypt(true); else addPeer(MTK_MAC);
  addPeer(P2P_MAC);
}

static void sendRawAction(uint8_t fc0, const char *msg, const uint8_t *da) {
  uint8_t sta[6] = {0};
  uint8_t frame[128];
  size_t plen = strlen(msg);
  if (plen > 64) plen = 64;
  esp_wifi_get_mac(WIFI_IF_STA, sta);
  memset(frame, 0, sizeof(frame));
  size_t off = 0;
  frame[off++] = fc0;              /* 0xD0 Action or 0xE0 Action No Ack */
  frame[off++] = 0x00;
  frame[off++] = 0x00; frame[off++] = 0x00;
  memcpy(frame + off, da, 6); off += 6;        /* addr1 DA */
  memcpy(frame + off, sta, 6); off += 6;       /* addr2 SA */
  memset(frame + off, 0xff, 6); off += 6;      /* addr3 BSSID broadcast */
  frame[off++] = 0x00; frame[off++] = 0x00;    /* seq */
  frame[off++] = 0x7f;
  frame[off++] = 0x18; frame[off++] = 0xfe; frame[off++] = 0x34;
  frame[off++] = 0x11; frame[off++] = 0x22; frame[off++] = 0x33; frame[off++] = 0x44;
  frame[off++] = 0xdd;
  frame[off++] = (uint8_t)(5 + plen);
  frame[off++] = 0x18; frame[off++] = 0xfe; frame[off++] = 0x34;
  frame[off++] = 0x04; frame[off++] = 0x01;    /* ESP-NOW v1 */
  memcpy(frame + off, msg, plen); off += plen;
  esp_err_t err = esp_wifi_80211_tx(WIFI_IF_STA, frame, (int)off, true);
  Serial.printf("RAW_TX fc=%02x len=%u rc=%d text=%s\n", fc0, (unsigned)off, (int)err, msg);
}

static void sendRawProbeReq(const char *ssid) {
  uint8_t sta[6] = {0};
  uint8_t frame[128];
  size_t slen = strlen(ssid);
  if (slen > 32) slen = 32;
  esp_wifi_get_mac(WIFI_IF_STA, sta);
  memset(frame, 0, sizeof(frame));
  size_t off = 0;
  frame[off++] = 0x40; frame[off++] = 0x00;    /* Probe Request */
  frame[off++] = 0x00; frame[off++] = 0x00;
  memset(frame + off, 0xff, 6); off += 6;      /* DA broadcast */
  memcpy(frame + off, sta, 6); off += 6;       /* SA */
  memset(frame + off, 0xff, 6); off += 6;      /* BSSID broadcast */
  frame[off++] = 0x00; frame[off++] = 0x00;    /* seq */
  frame[off++] = 0x00;                         /* SSID IE */
  frame[off++] = (uint8_t)slen;
  memcpy(frame + off, ssid, slen); off += slen;
  frame[off++] = 0x01; frame[off++] = 0x01; frame[off++] = 0x82; /* rates */
  esp_err_t err = esp_wifi_80211_tx(WIFI_IF_STA, frame, (int)off, true);
  Serial.printf("RAW_TX fc=40 len=%u rc=%d ssid=%s\n", (unsigned)off, (int)err, ssid);
}

static void handleLine(char *line) {
  while (*line == ' ' || *line == '\t') line++;
  if (line[0] == '\0') return;
  if (line[0] == 'c' && (line[1] == ' ' || line[1] == '\0')) {
    setChannel(atoi(line + 2));
  } else if (line[0] == 'p' && (line[1] == ' ' || line[1] == '\0')) {
    sendRawProbeReq(line[1] ? line + 2 : "probe-test");
  } else if (line[0] == 'x' && (line[1] == ' ' || line[1] == '\0')) {
    sendRawAction(0xd0, line[1] ? line + 2 : "raw-D0-bcast", BCAST_MAC);
  } else if (line[0] == 'z' && (line[1] == ' ' || line[1] == '\0')) {
    sendRawAction(0xd0, line[1] ? line + 2 : "raw-D0-uni", MTK_MAC);
  } else if (line[0] == 'y' && (line[1] == ' ' || line[1] == '\0')) {
    sendRawAction(0xe0, line[1] ? line + 2 : "raw-E0-bcast", BCAST_MAC);
  } else if (line[0] == 'b' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-bcast";
    esp_err_t err = esp_now_send(BCAST_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ESPNOW_TX_SEND dst=FF:FF:FF:FF:FF:FF len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'n' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "null-peer-bcast";
    esp_err_t err = esp_now_send(NULL, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ESPNOW_TX_SEND dst=NULL len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'm' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "ch0-bcast";
    esp_now_del_peer(BCAST_MAC);
    addPeerOnChannel(BCAST_MAC, 0);
    esp_err_t err = esp_now_send(BCAST_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ESPNOW_TX_SEND dst=FF:FF:FF:FF:FF:FF(ch0) len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'r' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "restore-bcast-ch";
    esp_now_del_peer(BCAST_MAC);
    addPeerOnChannel(BCAST_MAC, g_channel);
    Serial.printf("BCAST_PEER_RESTORED ch=%u\n", g_channel);
  } else if (line[0] == 'e' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-encrypted";
    setMtkEncrypt(true);
    esp_err_t err = esp_now_send(MTK_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ENC_TX_SEND dst=00:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'd' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-plain";
    setMtkEncrypt(false);
    esp_err_t err = esp_now_send(MTK_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("PLAIN_TX_SEND dst=00:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'i' && (line[1] == ' ' || line[1] == '\0')) {
    printMtkPeer("MTK_PEER_INFO");
  } else if (line[0] == 'u' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-unicast";
    setMtkEncrypt(false);
    esp_err_t err = esp_now_send(MTK_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ESPNOW_TX_SEND dst=00:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'w' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-p2p-unicast";
    esp_err_t err = esp_now_send(P2P_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ESPNOW_TX_SEND dst=02:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'q' && (line[1] == ' ' || line[1] == '\0')) {
    sendRawAction(0xd0, line[1] ? line + 2 : "raw-D0-p2p-uni", P2P_MAC);
  } else if (line[0] == 'h' || line[0] == '?') {
    Serial.println("CMDS: b <text> | e <text> encrypted to wlan0 | d <text> plain to wlan0 | i peer-info | u <text> plain to wlan0 | w <text> plain to p2p0 | n/m/r/c/x/z/q/p/y as before");
  } else {
    Serial.printf("UNKNOWN_CMD %s\n", line);
  }
}

void loop() {
  static char buf[512];
  static size_t pos = 0;
  while (Serial.available() > 0) {
    int c = Serial.read();
    if (c < 0) break;
    if (c == '\r' || c == '\n') {
      if (pos > 0) {
        buf[pos] = '\0';
        handleLine(buf);
        pos = 0;
      }
    } else if (pos < sizeof(buf) - 1) {
      buf[pos++] = (char)c;
    }
  }
  delay(5);
}
