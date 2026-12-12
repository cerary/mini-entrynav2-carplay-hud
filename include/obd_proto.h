#ifndef MINI_OBD_PROTO_H
#define MINI_OBD_PROTO_H

#include <stddef.h>
#include <stdint.h>
#include <signal.h>

#ifdef __cplusplus
extern "C" {
#endif

/* HSFZ constants */
#define OBD_HSFZ_TCP_PORT       6801u
#define OBD_HSFZ_UDP_PORT       6811u
#define OBD_HSFZ_TESTER_ADDR    0xF4u
#define OBD_HSFZ_TYPE_DATA      0x0001u
#define OBD_HSFZ_TYPE_ACK       0x0002u
#define OBD_HSFZ_TYPE_IDENT     0x0011u
#define OBD_HSFZ_TYPE_ALIVE_REQ 0x0012u
#define OBD_HSFZ_TYPE_ALIVE_RSP 0x0013u

/* MOST Diagnosis Tunnel constants (FBlock 0x06 / Inst 0xF0 / Fkt 0x050 / Routine 0x0F0B) */
#define OBD_MOST_FBLOCK         0x06u
#define OBD_MOST_INST           0xF0u
#define OBD_MOST_FKT            0x050u
#define OBD_MOST_OP_START       0x00u
#define OBD_MOST_SOURCE_HU      0x63u
#define OBD_MOST_ROUTINE_DIAG   0x0F0Bu

/* Exchange return codes */
#define OBD_ERR_LINK            (-1)  /* transport/socket error or forbidden request */
#define OBD_ERR_NRC             (-2)  /* negative UDS response (see *nrc_out) */
#define OBD_ERR_TIMEOUT         (-3)  /* no answer before deadline */
#define OBD_ERR_BUSY            (-4)  /* 0x21 busy */

typedef struct {
    char ip[16];
    char diag_adr[8];
    char info[128];
} ObdGatewayHit;

typedef struct {
    uint32_t code;    /* 24-bit BMW/UDS DTC code */
    uint8_t  status;  /* UDS DTC status mask byte */
} ObdDtcEntry;

/* Strictly read-only request allowlist:
 *   - 0x01 <pid>            (OBD Mode 01 current data, len == 2)
 *   - 0x22 <hi> <lo>        (UDS ReadDataByIdentifier, len == 3)
 *   - 0x19 0x01 <mask>      (UDS ReportNumberOfDTCByStatusMask, len == 3)
 *   - 0x19 0x02 <mask>      (UDS ReportDTCByStatusMask, len == 3)
 * Any write, session change, routine control, or clear-DTC (0x14) is refused.
 */
int obd_is_readonly_req(const uint8_t *req, size_t len);

/* Monotonic clock in milliseconds. */
uint64_t obd_mono_ms(void);

/* Format bytes as uppercase hex ("AA BB CC"). */
void obd_format_hex(const uint8_t *buf, size_t len, char *out, size_t out_cap);

/* MOST Diagnosis Tunnel framing/parsing (pure functions, unit-testable on host). */
size_t obd_most_frame(uint8_t ecu, const uint8_t *req, size_t req_len,
                      uint8_t *out, size_t out_cap);

/* Returns:
 *   1  : positive tunnel response; sets *inner_out and *inner_len_out
 *  -2  : tunnel routine itself refused (7F 31 <nrc>); sets *nrc_out
 *   0  : unrelated message
 */
int obd_most_parse(const uint8_t *msg, size_t msg_len,
                   const uint8_t **inner_out, size_t *inner_len_out,
                   uint8_t *nrc_out);

/* HSFZ UDP identification discovery.
 * Broadcasts 00 00 00 00 00 11 to bcast_ip (default "169.254.255.255") on udp_port.
 * Returns number of hits stored in hits[0..max_hits-1], or -1 on socket error.
 */
int obd_hsfz_discover(const char *bcast_ip, uint16_t udp_port,
                      unsigned timeout_ms,
                      ObdGatewayHit *hits, size_t max_hits,
                      int *errno_out);

/* HSFZ TCP connect with bounded timeout. Returns socket fd >= 0, or -1 (sets *errno_out). */
int obd_hsfz_connect(const char *host, uint16_t tcp_port,
                     unsigned timeout_ms,
                     volatile sig_atomic_t *running,
                     int *errno_out);

/* HSFZ read-only UDS exchange over connected TCP fd.
 * Handles 0x0002 ACK, 0x0012 alive-check (replies 0x0013), and NRC 0x78 Pending.
 * Returns positive reply length (>0), OBD_ERR_NRC (-2), OBD_ERR_TIMEOUT (-3), or OBD_ERR_LINK (-1).
 */
int obd_hsfz_exchange(int fd, uint8_t ecu,
                      const uint8_t *req, size_t req_len,
                      uint8_t *reply, size_t reply_cap,
                      unsigned timeout_ms,
                      uint8_t *nrc_out,
                      unsigned *pending_count_out,
                      volatile sig_atomic_t *running);

/* Decode UDS 59 02 <availMask> [DTC3 status1]... reply.
 * Returns number of DTCs decoded (up to max_entries), sets *avail_mask_out and *total_count_out.
 * Returns -1 if malformed.
 */
int obd_parse_dtc_list(const uint8_t *reply, size_t reply_len,
                       uint8_t *avail_mask_out,
                       size_t *total_count_out,
                       ObdDtcEntry *entries, size_t max_entries);

/* Decode a BMW UDS 0x22 DID payload (bytes AFTER 62 <hi> <lo>).
 * Returns 1 if decoded plausibly (writes human string to desc_out and numeric value to val_out), 0 otherwise.
 */
int obd_decode_bmw_did(uint8_t ecu, uint16_t did,
                       const uint8_t *payload, size_t payload_len,
                       double *val_out, char *desc_out, size_t desc_cap);

/* Decode an OBD-II Mode 01 PID payload (bytes AFTER 41 <pid>).
 * Returns 1 if decoded, 0 otherwise.
 */
int obd_decode_obd_pid(uint8_t pid,
                       const uint8_t *payload, size_t payload_len,
                       double *val_out, char *desc_out, size_t desc_cap);

#ifdef __cplusplus
}
#endif

#endif /* MINI_OBD_PROTO_H */
