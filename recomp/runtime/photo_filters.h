// The filters of Photo Mode (photomode.cpp), which the host of a LAN race may set for everybody too (race_mods.h). A filter's row is its number
// in the renderer's photo.frag.
#pragma once
struct PhotoFilter { int row; const char *name; };
const PhotoFilter kPhotoFilters[] = {
    {0, "None"}, {8, "Black & White"}, {1, "Sepia"}, {2, "Noir"}, {3, "Cinematic"}, {4, "Bleach Bypass"}, {5, "Cross Process"},
    {6, "Vintage"}, {7, "Vignette"}, {9, "Portra"}, {10, "Cinestill 800T"}, {11, "Classic Chrome"}, {12, "Synthwave"},
    {13, "Infrared"}, {14, "Faded Matte"}, {15, "Thermal"}};
const int kPhotoFilterCount = (int)(sizeof kPhotoFilters / sizeof *kPhotoFilters);
