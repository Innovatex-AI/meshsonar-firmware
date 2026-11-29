// Small JSON reader (our own code) for the local app API's request bodies (MSAppApi.cpp). No heap of its own: it walks
// the text in place.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace MSJson {
  // C reader. Every function takes the value start and the end of the buffer; null means "missing / not that type".
  const char* ws(const char* p, const char* e);
  const char* skip(const char* p, const char* e, int depth = 0);           // past one value, or null on bad JSON
  const char* get(const char* obj, const char* e, const char* key);        // value of key in this object
  bool str(const char* v, const char* e, char* out, size_t cap);          // string value (escapes decoded, \u to UTF-8)
  bool num(const char* v, const char* e, double& out);
  bool boolean(const char* v, const char* e, bool& out);
  const char* first(const char* arr, const char* e);                       // first element of an array
  const char* next(const char* elem, const char* e);                       // next element, or null at the end
  // conveniences on an object
  bool getStr(const char* obj, const char* e, const char* key, char* out, size_t cap);
  double getNum(const char* obj, const char* e, const char* key, double dflt);
  bool getBool(const char* obj, const char* e, const char* key, bool dflt);
}
