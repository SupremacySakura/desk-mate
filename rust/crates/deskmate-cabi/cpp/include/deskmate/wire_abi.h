#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint8_t magic[2];
  uint8_t version;
  uint8_t type;
  uint16_t flags;
  uint8_t fragment_index;
  uint8_t fragment_total;
  uint32_t session_nonce;
  uint32_t video_stream_id;
  uint32_t seq;
  uint32_t payload_len;
  uint64_t timestamp_us;
} dm_wire_header;

typedef struct {
  uint32_t code;
  uint32_t action;
  const uint8_t* detail;
  size_t detail_len;
} dm_wire_error;

typedef struct {
  void (*encode)(const dm_wire_header* header, uint8_t* out_32_bytes);
  dm_wire_error (*decode)(const uint8_t* wire, size_t len, dm_wire_header* out);
} dm_wire_api;

const dm_wire_api* dm_wire_v1(void);

#ifdef __cplusplus
}
#endif
