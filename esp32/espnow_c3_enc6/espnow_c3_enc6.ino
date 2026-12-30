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
#if __has_include(<esp_arduino_version.h>)
#include <esp_arduino_version.h>
#endif
#ifndef ESP_ARDUINO_VERSION_MAJOR
#define ESP_ARDUINO_VERSION_MAJOR 2
#endif

// AirM2M_CORE_ESP32C3 onboard USB Type-C is wired to the ESP32-C3 native
// USB Serial/JTAG. With the board default CDCOnBoot=Disabled, Arduino's
// Serial maps to UART0 instead of USB, so the USB-C console stays silent.
// Build with FQBN: esp32:esp32:AirM2M_CORE_ESP32C3:CDCOnBoot=cdc
#if !ARDUINO_USB_CDC_ON_BOOT
#error "AirM2M_CORE_ESP32C3 USB Type-C console requires CDCOnBoot=cdc (ARDUINO_USB_CDC_ON_BOOT=1)"
#endif

static uint8_t g_channel = 3;

static const uint8_t MTK_MAC[6] = {0x00, 0x0a, 0xf5, 0x90, 0x53, 0x43};
static const uint8_t P2P_MAC[6] = {0x02, 0x0a, 0xf5, 0x90, 0x53, 0x43};
static const uint8_t BCAST_MAC[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

/* ESP-NOW CCMP test keys (16 bytes, ASCII). Key A is the default; key B is
 * used for key-rotation / per-peer key tests. */
static const uint8_t PMK_A[16] = {'p','m','k','1','2','3','4','5','6','7','8','9','0','1','2','3'};
static const uint8_t PMK_B[16] = {'p','m','k','B','2','3','4','5','6','7','8','9','0','1','2','3'};
static const uint8_t LMK_A[16] = {'l','m','k','1','2','3','4','5','6','7','8','9','0','1','2','3'};
static const uint8_t LMK_B[16] = {'l','m','k','B','2','3','4','5','6','7','8','9','0','1','2','3'};
static uint8_t g_pmk[16];
static uint8_t g_lmk[16];
static bool g_mtkEncrypt = false;
static bool g_p2pEncrypt = false;

/* Raw long-frame upload buffer for encrypted v2 tests (host -> serial -> raw TX). */
static uint8_t g_rawbuf[2048];
static size_t g_rawlen = 0;
static uint8_t g_longbuf[ESP_NOW_MAX_DATA_LEN_V2 ? ESP_NOW_MAX_DATA_LEN_V2 : 1470];

static int hexNibble(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static void printHexKey(const char *tag, const uint8_t *key) {
  Serial.printf("%s=", tag);
  for (int i = 0; i < 16; i++) Serial.printf("%02x", key[i]);
  Serial.println();
}

static void printMac(const uint8_t *mac) {
  Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

#if ESP_ARDUINO_VERSION_MAJOR >= 3
static void printRecvPayload(const uint8_t *data, int len) {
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

static void onRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  const uint8_t *mac = info ? info->src_addr : (const uint8_t *)"";
  Serial.print("ESPNOW_RX src=");
  if (info && info->src_addr) printMac(info->src_addr);
  printRecvPayload(data, len);
}

static void onSent(const wifi_tx_info_t *info, esp_now_send_status_t status) {
  Serial.print("ESPNOW_TX_CB dst=");
  if (info && info->des_addr) printMac(info->des_addr);
  Serial.printf(" status=%s\n", status == ESP_NOW_SEND_SUCCESS ? "SUCCESS" : "FAIL");
}
#else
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
#endif

static bool addPeerCfg(const uint8_t *mac, bool encrypt) {
  esp_now_peer_info_t peer;
  memset(&peer, 0, sizeof(peer));
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = g_channel;
  peer.encrypt = encrypt;
  if (encrypt) memcpy(peer.lmk, g_lmk, 16);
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

static void printPeerInfo(const char *tag, const uint8_t *mac) {
  esp_now_peer_info_t q;
  memset(&q, 0, sizeof(q));
  esp_err_t gerr = esp_now_get_peer(mac, &q);
  Serial.printf("%s get_err=%d encrypt=%d lmk=", tag, (int)gerr, q.encrypt ? 1 : 0);
  for (int i = 0; i < 16; i++) Serial.printf("%02x", q.lmk[i]);
  Serial.println();
}

static bool configurePeer(const uint8_t *mac, bool enc, bool *flag, const char *tag) {
  esp_now_del_peer(mac);
  bool ok = addPeerCfg(mac, enc);
  *flag = enc;
  Serial.printf("%s_SET encrypt=%d ok=%d\n", tag, enc ? 1 : 0, ok ? 1 : 0);
  if (!strcmp(tag, "MTK_PEER"))
    printPeerInfo("MTK_PEER_INFO", mac);
  else
    printPeerInfo("P2P_PEER_INFO", mac);
  return ok;
}

static bool setMtkEncrypt(bool enc) {
  return configurePeer(MTK_MAC, enc, &g_mtkEncrypt, "MTK_PEER");
}

static bool setP2PEncrypt(bool enc) {
  return configurePeer(P2P_MAC, enc, &g_p2pEncrypt, "P2P_PEER");
}

static void reapplyEncryptedPeers(void) {
  if (g_mtkEncrypt) setMtkEncrypt(true);
  if (g_p2pEncrypt) setP2PEncrypt(true);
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
  memcpy(g_pmk, PMK_A, 16);
  memcpy(g_lmk, LMK_A, 16);
  esp_err_t pmkerr = esp_now_set_pmk(g_pmk);
  Serial.printf("PMK_SET rc=%d\n", (int)pmkerr);
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  {
    uint32_t ver = 0;
    esp_err_t vrc = esp_now_get_version(&ver);
    Serial.printf("ESPNOW_VERSION rc=%d ver=0x%lx\n", (int)vrc, (unsigned long)ver);
  }
#endif
  printHexKey("PMK_INFO", g_pmk);
  printHexKey("LMK_INFO", g_lmk);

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
  if (g_p2pEncrypt) setP2PEncrypt(true); else addPeer(P2P_MAC);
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
  if (line[0] == 'U' && (line[1] == '\0' || line[1] == ' ')) {
    g_rawlen = 0;
    Serial.println("RAW_BUF_RESET");
  } else if (line[0] == 'Y' && (line[1] == ' ' || line[1] == '\0')) {
    const char *h = (line[1] == ' ') ? line + 2 : "";
    size_t n = 0;
    while (h[0] && h[1]) {
      int hi = hexNibble(h[0]), lo = hexNibble(h[1]);
      if (hi < 0 || lo < 0) break;
      if (g_rawlen < sizeof(g_rawbuf)) g_rawbuf[g_rawlen++] = (uint8_t)((hi << 4) | lo);
      h += 2; n++;
    }
  } else if (line[0] == 'Z' && (line[1] == '\0' || line[1] == ' ')) {
    esp_err_t err = esp_wifi_80211_tx(WIFI_IF_STA, g_rawbuf, (int)g_rawlen, true);
    Serial.printf("RAW_LONG_TX len=%u rc=%d\n", (unsigned)g_rawlen, (int)err);
  } else if (line[0] == 'c' && (line[1] == ' ' || line[1] == '\0')) {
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
  } else if (line[0] == 'f' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-encrypted-ap";
    setP2PEncrypt(true);
    esp_err_t err = esp_now_send(P2P_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ENC_TX_SEND_P2P dst=02:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'F' && (line[1] == ' ' || line[1] == '\0')) {
    /* Like f, but configure the encrypted P2P/AP peer only once, so repeated
     * sends keep the existing peer/key state (tests TX PN increment). */
    const char *msg = line[1] ? line + 2 : "hello-encrypted-ap-keep";
    if (!g_p2pEncrypt) setP2PEncrypt(true);
    esp_err_t err = esp_now_send(P2P_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ENC_TX_SEND_P2P_KEEP dst=02:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'L' && (line[1] == ' ' || line[1] == '\0')) {
    /* Send a long (>250B, up to 1470B) encrypted ESP-NOW payload to the
     * P2P/AP MAC peer. Tests ESP-NOW v2 TX support in newer ESP-IDF/core. */
    int n = atoi(line + 2);
    if (n < 0) n = 0;
    if (n > (int)sizeof(g_longbuf)) n = (int)sizeof(g_longbuf);
    char pat[24];
    snprintf(pat, sizeof(pat), "ESPLONG_%d|", n);
    int pl = strlen(pat);
    for (int i = 0; i < n; i++) g_longbuf[i] = (uint8_t)pat[i % pl];
    if (!g_p2pEncrypt) setP2PEncrypt(true);
    esp_err_t err = esp_now_send(P2P_MAC, g_longbuf, (size_t)n);
    Serial.printf("ENC_LONG_SEND dst=02:0A:F5:90:53:43 len=%d rc=%d\n", n, (int)err);
  } else if (line[0] == 'E' && (line[1] == ' ' || line[1] == '\0')) {
    /* Like e, but configure the encrypted MT6735 device peer only once. */
    const char *msg = line[1] ? line + 2 : "hello-encrypted-keep";
    if (!g_mtkEncrypt) setMtkEncrypt(true);
    esp_err_t err = esp_now_send(MTK_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ENC_TX_SEND_KEEP dst=00:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'd' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-plain";
    setMtkEncrypt(false);
    esp_err_t err = esp_now_send(MTK_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("PLAIN_TX_SEND dst=00:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'k' && (line[1] == ' ' || line[1] == '\0' || line[1] == '\0')) {
    const char *arg = (line[1] == ' ') ? line + 2 : "";
    if (!strcmp(arg, "a")) memcpy(g_lmk, LMK_A, 16);
    else if (!strcmp(arg, "b")) memcpy(g_lmk, LMK_B, 16);
    else if (strlen(arg) >= 16) memcpy(g_lmk, arg, 16);
    else { Serial.println("LMK_BAD use: k a | k b | k <16chars>"); goto done_line; }
    Serial.println("LMK_SELECTED");
    printHexKey("LMK_INFO", g_lmk);
  } else if (line[0] == 's' && (line[1] == ' ' || line[1] == '\0')) {
    const char *arg = (line[1] == ' ') ? line + 2 : "";
    if (!strcmp(arg, "a")) memcpy(g_pmk, PMK_A, 16);
    else if (!strcmp(arg, "b")) memcpy(g_pmk, PMK_B, 16);
    else { Serial.println("PMK_BAD use: s a | s b"); goto done_line; }
    esp_err_t rc = esp_now_set_pmk(g_pmk);
    Serial.printf("PMK_SET rc=%d\n", (int)rc);
    printHexKey("PMK_INFO", g_pmk);
    reapplyEncryptedPeers();
  } else if (line[0] == 'i' && (line[1] == ' ' || line[1] == '\0')) {
    printPeerInfo("MTK_PEER_INFO", MTK_MAC);
    printPeerInfo("P2P_PEER_INFO", P2P_MAC);
  } else if (line[0] == 'u' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-unicast";
    setMtkEncrypt(false);
    esp_err_t err = esp_now_send(MTK_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ESPNOW_TX_SEND dst=00:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'w' && (line[1] == ' ' || line[1] == '\0')) {
    const char *msg = line[1] ? line + 2 : "hello-p2p-unicast";
    setP2PEncrypt(false);
    esp_err_t err = esp_now_send(P2P_MAC, (const uint8_t *)msg, strlen(msg));
    Serial.printf("ESPNOW_TX_SEND dst=02:0A:F5:90:53:43 len=%u rc=%d text=%s\n",
                  (unsigned)strlen(msg), (int)err, msg);
  } else if (line[0] == 'q' && (line[1] == ' ' || line[1] == '\0')) {
    sendRawAction(0xd0, line[1] ? line + 2 : "raw-D0-p2p-uni", P2P_MAC);
  } else if (line[0] == 'h' || line[0] == '?') {
    Serial.println("CMDS: b|e|d|f|E|F|u|w text | k a|b|<16chars> | s a|b | i | c ch | x|z|q|y raw | p ssid");
  } else {
    Serial.printf("UNKNOWN_CMD %s\n", line);
  }
done_line:
  ;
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
