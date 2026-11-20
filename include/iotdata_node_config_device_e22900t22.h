#ifndef IOTDATA_NODE_CONFIG_DEVICE_E22900T22_H
#define IOTDATA_NODE_CONFIG_DEVICE_E22900T22_H

// -----------------------------------------------------------------------------------------------------------------------------------------
// iotdata_node_config_device_e22900t22.h - CONFIG rows for the E22-900T22 radio.
//
// ONE FILE PER DEVICE, named for the device, next to the driver. The config system is here and the
// driver is here, so what of that driver is SETTABLE belongs here too -- not in whichever
// application happened to want it first. It lived in iotdata-example, which meant the relay (in
// iotdata-device, with no dependency on the examples and no business acquiring one) could not reach
// it and hand-rolled the same two fields instead.
//
// The pattern for the next one: iotdata_node_config_device_<driver>.h, holding the validators, the
// IOTDATA_NODE_CONFIG_ENTRIES_<THING> block, and the apply() that turns the table back into whatever
// struct the driver takes.
//
//     #include "iotdata_node_config.h"                      // the types
//     #include "iotdata_node_config_device_e22900t22.h"     // the validators and the row block
//     #define IOTDATA_NODE_CONFIG_ENTRIES(X)
//         X(...this app's own...)
//         IOTDATA_NODE_CONFIG_ENTRIES_LORA(X)
//     #include "iotdata_node_config.h"                      // expand
//     #include "iotdata_node_config_device_e22900t22.h"     // now iotdata_node_config_lora_apply()
//
// Requires d_interface_e22900t22.h, for lora_config_t and the defaults below.
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_LORA_MODULE
#define IOTDATA_NODE_CONFIG_LORA_MODULE LORA_MODULE_DIP
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_ADDRESS
#define IOTDATA_NODE_CONFIG_LORA_ADDRESS LORA_E22_ADDRESS_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_NETWORK
#define IOTDATA_NODE_CONFIG_LORA_NETWORK LORA_E22_NETWORK_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_CHANNEL
#define IOTDATA_NODE_CONFIG_LORA_CHANNEL LORA_CHANNEL_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_TRANSMIT_POWER
#define IOTDATA_NODE_CONFIG_LORA_TRANSMIT_POWER LORA_TRANSMIT_POWER_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_PACKET_RATE
#define IOTDATA_NODE_CONFIG_LORA_PACKET_RATE LORA_PACKET_RATE_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_PACKET_SIZE
#define IOTDATA_NODE_CONFIG_LORA_PACKET_SIZE LORA_PACKET_SIZE_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_LBT
#define IOTDATA_NODE_CONFIG_LORA_LBT LORA_LISTEN_BEFORE_TRANSMIT_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_CRYPT
#define IOTDATA_NODE_CONFIG_LORA_CRYPT LORA_CRYPT_DEFAULT
#endif
#ifndef IOTDATA_NODE_CONFIG_LORA_DEBUG
#define IOTDATA_NODE_CONFIG_LORA_DEBUG LORA_DEBUG_DEFAULT
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

static inline bool iotdata_node_config_lora_rate_known(const uint64_t bps) {
    return bps == 300u || bps == 1200u || bps == 2400u || bps == 4800u || bps == 9600u || bps == 19200u || bps == 38400u || bps == 62500u;
}

static inline bool iotdata_node_config_lora_packet_rate_ok(__attribute__((unused)) const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v,
                                                           __attribute__((unused)) const struct iotdata_node_config_update *const u) {
    return iotdata_node_config_lora_rate_known(v->u);
}

static inline bool iotdata_node_config_lora_tx_power_ok(__attribute__((unused)) const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v,
                                                        __attribute__((unused)) const struct iotdata_node_config_update *const u) {
    return v->u == 30u || v->u == 22u || v->u == 17u || v->u == 13u || v->u == 10u;
}

static inline bool iotdata_node_config_lora_packet_size_ok(__attribute__((unused)) const iotdata_node_config_row_t *const row, const iotdata_node_config_value_t *const v,
                                                           __attribute__((unused)) const struct iotdata_node_config_update *const u) {
    return v->u == 240u || v->u == 128u || v->u == 64u || v->u == 32u;
}

// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_LORA_NOTIFY
static inline bool iotdata_node_config_lora_changed(__attribute__((unused)) const iotdata_node_config_row_t *const row, __attribute__((unused)) const iotdata_node_config_value_t *const was,
                                                    __attribute__((unused)) const iotdata_node_config_info_t *const info) {
    return true;
}
#define IOTDATA_NODE_CONFIG_LORA_NOTIFY iotdata_node_config_lora_changed
#endif

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#define IOTDATA_NODE_CFGID_LORA_ADDRESS        0x030
#define IOTDATA_NODE_CFGID_LORA_NETWORK        0x031
#define IOTDATA_NODE_CFGID_LORA_CHANNEL        0x032
#define IOTDATA_NODE_CFGID_LORA_TRANSMIT_POWER 0x033
#define IOTDATA_NODE_CFGID_LORA_PACKET_RATE    0x034
#define IOTDATA_NODE_CFGID_LORA_PACKET_SIZE    0x035
#define IOTDATA_NODE_CFGID_LORA_LBT            0x036
#define IOTDATA_NODE_CFGID_LORA_CRYPT          0x037
#define IOTDATA_NODE_CFGID_LORA_DEBUG          0x038

#define IOTDATA_NODE_CONFIG_ENTRIES_LORA(X) \
    X(LORA_ADDRESS, IOTDATA_NODE_CFGID_LORA_ADDRESS, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_LORA_ADDRESS, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_LORA_NOTIFY, "E22 address") \
    X(LORA_NETWORK, IOTDATA_NODE_CFGID_LORA_NETWORK, U8, 0, 0xFF, IOTDATA_NODE_CONFIG_LORA_NETWORK, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_LORA_NOTIFY, "E22 network, to separate co-located networks") \
    X(LORA_CHANNEL, IOTDATA_NODE_CFGID_LORA_CHANNEL, U8, 0, 83, IOTDATA_NODE_CONFIG_LORA_CHANNEL, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_LORA_NOTIFY, "lora radio channel") \
    X(LORA_TRANSMIT_POWER, IOTDATA_NODE_CFGID_LORA_TRANSMIT_POWER, U8, 10, 22, IOTDATA_NODE_CONFIG_LORA_TRANSMIT_POWER, IOTDATA_NODE_CONFIG_FLAG_REBOOT, iotdata_node_config_lora_tx_power_ok, IOTDATA_NODE_CONFIG_LORA_NOTIFY, \
      "transmit power in dBm") \
    X(LORA_PACKET_RATE, IOTDATA_NODE_CFGID_LORA_PACKET_RATE, U16, 300, 62500, IOTDATA_NODE_CONFIG_LORA_PACKET_RATE, IOTDATA_NODE_CONFIG_FLAG_REBOOT, iotdata_node_config_lora_packet_rate_ok, IOTDATA_NODE_CONFIG_LORA_NOTIFY, \
      "on-air bit rate, lower reaches further and takes longer") \
    X(LORA_PACKET_SIZE, IOTDATA_NODE_CFGID_LORA_PACKET_SIZE, U8, 32, 240, IOTDATA_NODE_CONFIG_LORA_PACKET_SIZE, IOTDATA_NODE_CONFIG_FLAG_REBOOT, iotdata_node_config_lora_packet_size_ok, IOTDATA_NODE_CONFIG_LORA_NOTIFY, \
      "sub-packet size in bytes") \
    X(LORA_LBT, IOTDATA_NODE_CFGID_LORA_LBT, BOOL, 0, 1, IOTDATA_NODE_CONFIG_LORA_LBT, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_LORA_NOTIFY, "listen before transmitting, so two radios do not talk over each other") \
    X(LORA_CRYPT, IOTDATA_NODE_CFGID_LORA_CRYPT, U16, 0, 0xFFFF, IOTDATA_NODE_CONFIG_LORA_CRYPT, IOTDATA_NODE_CONFIG_FLAG_REBOOT, NULL, IOTDATA_NODE_CONFIG_LORA_NOTIFY, "E22 crypt key (0 = off), obfuscation, not encryption") \
    X(LORA_DEBUG, IOTDATA_NODE_CFGID_LORA_DEBUG, BOOL, 0, 1, IOTDATA_NODE_CONFIG_LORA_DEBUG, IOTDATA_NODE_CONFIG_FLAG_LOCAL, NULL, NULL, "debug: log driver activity")

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_DEVICE_E22900T22_H */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#if defined(IOTDATA_NODE_CONFIG_EXPANDED) && !defined(IOTDATA_NODE_CONFIG_DEVICE_E22900T22_APPLIED)
#define IOTDATA_NODE_CONFIG_DEVICE_E22900T22_APPLIED

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#ifndef IOTDATA_NODE_CONFIG_NO_APPLY

static inline void iotdata_node_config_lora_apply(lora_config_t *const c) {
    if (c != NULL) {
        c->module = IOTDATA_NODE_CONFIG_LORA_MODULE;
        c->rssi_packet = LORA_RSSI_PACKET_DEFAULT;
        c->rssi_channel = LORA_RSSI_CHANNEL_DEFAULT;
        c->e22_address = iotdata_node_config_u16(LORA_ADDRESS);
        c->e22_network = iotdata_node_config_u8(LORA_NETWORK);
        c->channel = iotdata_node_config_u8(LORA_CHANNEL);
        c->transmit_power = iotdata_node_config_u8(LORA_TRANSMIT_POWER);
        c->air_data_rate = iotdata_node_config_u16(LORA_PACKET_RATE);
        c->packet_size = iotdata_node_config_u8(LORA_PACKET_SIZE);
        c->listen_before_transmit = iotdata_node_config_bool(LORA_LBT);
        c->crypt = iotdata_node_config_u16(LORA_CRYPT);
        c->debug = iotdata_node_config_bool(LORA_DEBUG);
    }
}

#endif /* !IOTDATA_NODE_CONFIG_NO_APPLY */

// -----------------------------------------------------------------------------------------------------------------------------------------
// -----------------------------------------------------------------------------------------------------------------------------------------

#endif /* IOTDATA_NODE_CONFIG_EXPANDED && !IOTDATA_NODE_CONFIG_DEVICE_E22900T22_APPLIED */
