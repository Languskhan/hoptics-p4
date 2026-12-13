// Hoptics P4 MQTT observer: uploads every packet this node hears (and sends) to MQTT servers in the
// meshcoretomqtt / LetsMesh format (topics meshcore/<IATA>/<PUBKEY>/packets and /status).
// Slot 0 = LetsMesh analyzer-us (signs in with the node key). Slot 1 = a custom server (e.g. SacMesh).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define MQTT_SLOTS 2
#define MQTT_RAW_MAX 256
#define MQTT_PATH_MAX 64

typedef struct {
    uint8_t raw[MQTT_RAW_MAX]; uint16_t len;      // packet as sent on the air
    uint8_t path[MQTT_PATH_MAX];
    uint8_t ptype, hash_size, hops; bool direct, tx;
    uint16_t payload_len;
    float rssi, snr, score;
    uint8_t hash[8];
} mqtt_pkt_t;

enum { MQTT_AUTH_NONE = 0, MQTT_AUTH_JWT = 1, MQTT_AUTH_USERPASS = 2 };

typedef struct {
    bool on;              // observer uploads at all
    bool lm_on;           // LetsMesh analyzer-us
    bool c_on;            // custom server
    char iata[8];         // region code, e.g. SMF
    char c_url[128];      // mqtts://host:port or wss://host:port/path (TLS only)
    uint8_t c_auth;       // MQTT_AUTH_*
    char c_user[64];
    bool c_pass_set;      // a password is saved (it is never handed back out)
} mqtt_cfg_t;

typedef struct {
    bool enabled, connected;
    uint32_t sent;
    uint32_t drops;          // times the connection was lost since boot
    uint32_t down_s;         // seconds it has been not connected (0 while connected or off)
    char note[64];           // what is happening now, in plain words (keeps the last error reason)
} mqtt_slot_state_t;

#ifdef __cplusplus
extern "C" {
#endif
void mqtt_obs_start(void);
bool mqtt_obs_wanted(void);                         // cheap: is anyone listening?
void mqtt_obs_packet(const mqtt_pkt_t *p);          // from the mesh task; never blocks
void mqtt_obs_get_cfg(mqtt_cfg_t *out);
bool mqtt_obs_set_cfg(const mqtt_cfg_t *in, const char *new_pass, char *err, size_t errn);   // new_pass NULL = keep
void mqtt_obs_get_state(mqtt_slot_state_t out[MQTT_SLOTS], uint32_t *dropped);
#ifdef __cplusplus
}
#endif
