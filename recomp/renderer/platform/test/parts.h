// The parts of test_platform.
#pragma once

void test_pads();
void test_keys();
void test_window();                                     // one that is never shown
void test_crash_notes(const char *program);
int crash_as_asked(const char *how);                    // in a child process: does not come back
