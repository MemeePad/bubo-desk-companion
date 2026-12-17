#pragma once
#include <Arduino.h>
#include <Preferences.h>

namespace vault {

struct Link {
  String db, api, email, pass;
  uint8_t key[32];
  bool ok = false;
};

bool load(Preferences &p, Link &l);
bool pair(Preferences &p, const String &code, Link &l);
void forget(Preferences &p, Link &l);

constexpr size_t IV = 12, TAG = 16;
void sealRaw(const Link &l, const String &label, uint8_t *buf, size_t n);
bool openRaw(const Link &l, const String &label, uint8_t *buf, size_t n);
String seal(const Link &l, const String &label, const String &plain);
bool open(const Link &l, const String &label, const char *b64, String &plain);

String notifyTopic(const Link &l);
bool selfTest();

}
