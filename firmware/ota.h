#pragma once
#include <Arduino.h>
#include <Preferences.h>

namespace ota {

void begin(Preferences &p);
bool quietBoot();
void setAllowed(bool quiet);
void alive();
bool staged();
void restart(bool quiet);

void request();
bool due();
void run(const String &appUrl);
void watch(bool online);
bool check(const String &appUrl);

bool takeNews(String &note);

}
