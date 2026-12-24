// Streaming JSON reader for MeshSonar list answers ({"<array>": [ {row}, {row} ... ], ...}): no document in memory.
#pragma once
#include <string.h>
#include <stddef.h>

// Calls field(key, value, is_string) for every plain value of an object directly inside root.<array>[], and
// row_end() when such an object closes. Nested objects and arrays inside a row are skipped.
struct JRows {
  const char* target;
  bool nested = false;   // also hand over the fields of an object inside the row
  void (*field)(const char* key, const char* val, bool str);
  void (*row_end)();
  char ctype[10]; char ckey[10][14]; int depth = 0;
  bool expect_key[10];
  char key[24]; char val[72]; int vl = 0;
  int st = 0;   // 0 between tokens, 1 in string, 2 string escape, 3 literal, 4 unicode escape
  int uni = 0; bool str_is_key = false;
  bool after_colon = false;

  bool in_row() const { return depth == 3 && ctype[2] == '[' && strcmp(ckey[2], target) == 0 && ctype[1] == '{'; }
  bool in_nested() const { return nested && depth == 4 && ctype[4] == '{' && ctype[2] == '[' && strcmp(ckey[2], target) == 0; }
  void value_done(bool str) {
    if (in_row() || in_nested()) { val[vl] = 0; field(key, val, str); }
    after_colon = false;
    if (depth > 0 && depth < 10 && ctype[depth] == '{') expect_key[depth] = false;
  }
  void open(char t) {
    if (depth >= 9) { depth++; return; }   // too deep: tracked, ignored
    depth++;
    ctype[depth] = t;
    strncpy(ckey[depth], (depth >= 2 && ctype[depth - 1] == '{') ? key : "", 13); ckey[depth][13] = 0;
    expect_key[depth] = (t == '{');
    after_colon = false;
  }
  void close() {
    if (in_row() && ctype[3] == '{') row_end();
    if (depth > 0) depth--;
    if (depth > 0 && depth < 10 && ctype[depth] == '{') expect_key[depth] = false;
  }
  void feed(const char* s, size_t n) {
    for (size_t i = 0; i < n; i++) {
      char c = s[i];
      switch (st) {
        case 1:
          if (c == '\\') st = 2;
          else if (c == '"') {
            st = 0;
            if (str_is_key) { val[vl] = 0; strncpy(key, val, sizeof(key) - 1); key[sizeof(key) - 1] = 0; }
            else value_done(true);
          } else if (vl < (int)sizeof(val) - 1) val[vl++] = c;
          break;
        case 2:
          st = 1;
          if (c == 'u') { st = 4; uni = 0; }
          else if (vl < (int)sizeof(val) - 1) val[vl++] = (c == 'n' || c == 't' || c == 'r') ? ' ' : c;
          break;
        case 4:
          if (++uni == 4) { st = 1; if (vl < (int)sizeof(val) - 1) val[vl++] = '?'; }
          break;
        case 3:
          if (c == ',' || c == '}' || c == ']' || c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            st = 0; value_done(false); i--;   // handle the delimiter again
          } else if (vl < (int)sizeof(val) - 1) val[vl++] = c;
          break;
        default:
          if (c == '"') {
            st = 1; vl = 0;
            str_is_key = depth > 0 && depth < 10 && ctype[depth] == '{' && expect_key[depth] && !after_colon;
          } else if (c == '{' || c == '[') open(c);
          else if (c == '}' || c == ']') close();
          else if (c == ':') after_colon = true;
          else if (c == ',') { after_colon = false; if (depth > 0 && depth < 10 && ctype[depth] == '{') expect_key[depth] = true; }
          else if (c != ' ' && c != '\n' && c != '\r' && c != '\t') { st = 3; vl = 0; val[vl++] = c; }
      }
    }
  }
};

