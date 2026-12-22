#pragma once
#include <Arduino.h>
#include <NetworkClientSecure.h>

namespace push {

struct Target {
  String url, pub;
  uint8_t key[32];
  bool ok = false;
};

bool parse(const String &json, Target &t);
enum class Result : uint8_t { Sent, Failed, Gone };
Result send(NetworkClientSecure &tls, const Target &t, const String &contact);

}
