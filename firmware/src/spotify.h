#pragma once
#include <Arduino.h>
#include <Preferences.h>

#include "lgfx_bubo.h"
#include "style.h"
#include "ui.h"

namespace spotify {

struct Now {
  bool active = false;
  bool playing = false;
  String title, artist;
  uint32_t progressMs = 0, durationMs = 0;
  uint32_t sampledAt = 0;
  uint32_t trackVersion = 0;
};

void begin(Preferences &prefs, LGFX_Device &lcd);
bool configured();
void demo(bool on);
bool demoing();
void setAuth(const String &clientId, const String &refreshToken);
void forget();
bool exchangeCode(const String &clientId, const String &code, const String &verifier, const String &redirect,
                  String &err);
void printStatus();

bool now(Now &n);
bool takeStarted();
void togglePlay();
void next();
void prev();

style::RGB artColor();
style::RGB artColor2();
ui::Page &page();

}
