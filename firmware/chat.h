#pragma once
#include <Arduino.h>
#include <Preferences.h>

#include "lgfx_bubo.h"
#include "ui.h"

namespace chat {

void begin(Preferences &prefs, LGFX_Device &lcd);

bool takeArrived();
bool takeHeart();
bool hasNote();
void dismiss();
void replay();
void sendHeart();
ui::Page &notePage();

void startRecording();
void stopRecording(bool send);
bool recording();
ui::Page &recordPage();

void setVoiceGain(float g);

void printStatus();
void pair(const String &code);
void selfTestSoon();
void setFrom(const String &name);
void setAppUrl(const String &url);
String appUrl();
void fakeNote(const String &text, bool withVoice, const String &who = "");

}
