// Pictures of the generated town on every card there is.
#pragma once
#include "core/jobs.h"

namespace generated {
struct Town;
}
struct CardOf;

void test_pictures(const char *only, bool light_alone = false);           // "vulkan" or "direct3d11"; null: both
void test_window(const char *only);       // the same, into a window nobody sees
void test_cards(const char *only);        // what a card is asked for by itself
void test_parts();                      // the small pieces that need no card
void test_light_rules(const CardOf &info, core::JobPool &jobs, const generated::Town &town);               // the game's rules of light, one by one
void test_effects(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                   // smoke, glows, sparks, marks, trails
void test_cockpit(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                   // the view from behind the wheel
