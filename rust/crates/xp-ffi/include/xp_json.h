#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
  void* ctx;
  bool (*read)(void*, size_t offset, uint8_t*, size_t len);
  size_t size;
} XpJsonInput;
typedef enum {
  XP_JSON_MISSING,
  XP_JSON_OBJECT,
  XP_JSON_ARRAY,
  XP_JSON_STRING,
  XP_JSON_NUMBER,
  XP_JSON_TRUE,
  XP_JSON_FALSE,
  XP_JSON_NULL
} XpJsonType;
typedef struct {
  size_t begin;
  size_t end;
  uint32_t kind;
} XpJsonSpan;

bool xp_json_document(const XpJsonInput*, uint32_t depth, XpJsonSpan* root);
bool xp_json_member(const XpJsonInput*, XpJsonSpan, const uint8_t* key, size_t keyLen, XpJsonSpan* member);
bool xp_json_element(const XpJsonInput*, XpJsonSpan array, size_t* cursor, XpJsonSpan* element);
bool xp_json_cstring(const XpJsonInput*, XpJsonSpan, uint8_t* dest, size_t cap, size_t* length);
bool xp_json_text_equal(const XpJsonInput*, XpJsonSpan, XpJsonSpan, bool* equal);
bool xp_json_u32(const XpJsonInput*, XpJsonSpan, uint32_t* value);
#ifdef __cplusplus
}
#endif
