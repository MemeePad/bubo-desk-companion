#pragma once
#include <Arduino.h>

#include "style.h"

namespace daytime {

bool valid();
int daySec();
void hhmm(char out[5]);

void digitColors(int daySec, float out[4][3]);
style::RGB accent(int daySec);

float screenLevel(int daySec);
float ringLevel(int daySec);
bool sleepTime(int daySec);
bool quiet(int daySec);
float soundGain(int daySec, bool alarm);

}
