// Pictures of the generated town on every card there is.
#pragma once
#include <string_view>

#include "core/jobs.h"

namespace generated {
struct Town;
}
struct CardOf;

void test_pictures(const char *only, std::string_view group = {});       // "vulkan" or "direct3d11"; null: both. "light", "joined", "white", "counted" and the like: those tests alone
void test_window(const char *only);       // the same, into a window nobody sees
void test_cards(const char *only);        // what a card is asked for by itself
void test_parts();                      // the small pieces that need no card
void test_light_rules(const CardOf &info, core::JobPool &jobs, const generated::Town &town);               // the game's rules of light, one by one
void test_effects(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                   // smoke, glows, sparks, marks, trails
void test_joined(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                    // smooth edges out of the pictures before
void test_past_white(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                // a screen that shows more than white
void test_ranks(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                     // surfaces in one plane
void test_filter(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                    // which level of a picture and which texels
void test_two_players(const CardOf &info, core::JobPool &jobs, const generated::Town &town);               // two see what one does
void test_every_effect(const CardOf &info, core::JobPool &jobs, const generated::Town &town);              // each setting and effect by itself
void test_cockpit(const CardOf &info, core::JobPool &jobs, const generated::Town &town);                   // the view from behind the wheel
