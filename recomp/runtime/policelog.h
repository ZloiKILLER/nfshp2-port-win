// What the police say, whose car they mean, and why they are silent: the "police:" lines of speed.log (policelog.cpp).
#pragma once
#include "ps2.h"

void police_log_race_over();            // a race is left or started again, or the program ends: what was said and what was not, in one line
void police_log_library(u32 message);   // a message of the speech library's own (SPCHLOG_SaveMessage)
