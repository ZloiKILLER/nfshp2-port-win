// The ferns and low bushes by the road (the game's CS_BushA) under a car: pressed down, they lie for 20 s and rise (app/pressed_plants.h). In the
// game the first car threw such a plant up, twice its height in three steps, and it was gone for the rest of the race. All of this is the
// picture alone, with leaves and a rustle: what the game counts, its bodies and its recordings of a race are as they were.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

#include "game/track.h"

namespace game {

void ferns_body_moves(u32 body);        // a Smokeable's step: is it a plant's
bool ferns_body(u32 world_object);      // it is the body the game has made of a plant: not to be drawn, the plant itself is
// Once a frame, with where the game keeps the flags of each thing of the track; anew: they have changed. A plant that was hit is not hidden.
void ferns_hidden(const world::TrackScene &scene, std::span<const u32> flags_at, bool anew, std::vector<std::uint8_t> &hidden);
void ferns_end(render::Frame &frame, const Track &track);           // after all views: pressed plants go from their scenery to their things

} // namespace game
