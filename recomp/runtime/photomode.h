// Photo Mode, a trial build's (CMake HP2_DEBUGCAM=ON; photomode.cpp). window.cpp hands it the player's keys and gamepad.
#pragma once
#include <string>
#include <vector>

struct PhotoInput {
    float turn_x = 0, turn_y = 0;   // -1..1: right / up positive
    bool closer = false, farther = false;
    bool view = false, back = false, shot = false, hints = false;   // held now (the edges are photomode.cpp's)
    bool effect = false, filter = false;
    bool pad = false;               // the gamepad is what was used last (its icons in the hints)
};

bool pc_photo_on();                 // Photo Mode is up: the input is its own, the pointer hidden
void pc_photo_input(const PhotoInput &in);

// A hint at the picture's foot (photomode.cpp makes them, pcmenu.cpp lays them out): in a grid of three columns and three rows, its
// button's icon (a help character, 0x80 on) and its words; alts are every text the slot can have (the widest sets the column)
struct PhotoHint {
    int col = 0, row = 0;
    char icon = 0;
    std::string label;
    std::vector<std::string> alts;
};
