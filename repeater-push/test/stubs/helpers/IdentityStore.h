#pragma once
#include <Arduino.h>
#include <map>
#include <string>
#include <vector>
struct File {
  std::vector<uint8_t>* d = nullptr;
  size_t at = 0;
  operator bool() const { return d != nullptr; }
  int read(uint8_t* b, int n) { int k = 0; while (k < n && at < d->size()) b[k++] = (*d)[at++]; return k; }
  int write(const uint8_t* b, int n) { d->insert(d->end(), b, b + n); return n; }
  void close() {}
};
struct FakeFS {
  std::map<std::string, std::vector<uint8_t>> files;
  File open(const char* n, const char* mode = "r", bool create = false) {
    (void)create;
    File f;
    if (mode[0] == 'w') { files[n].clear(); f.d = &files[n]; }
    else if (files.count(n)) f.d = &files[n];
    return f;
  }
};
#define FILESYSTEM FakeFS
