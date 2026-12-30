// The paints that Extra Cars & Liveries adds, as a save has them.
#pragma once

struct AlphaPaint {
    unsigned car, paint, disc_paint;       // the car and the paint in the save; the nearest paint the disc has
};
const AlphaPaint kAlphaPaints[] = {
    {2, 60, 2},      // VIPERGTS, Viper Blue
    {2, 61, 1},      // VIPERGTS, Viper Blue w/ Silver Stripes
    {0, 60, 2},      // CORVETTE, Magnetic Red
    {0, 61, 5},      // CORVETTE, Light Pewter Metallic
    {9, 60, 4},      // MCLARENLM, Yellow
    {40, 60, 9},     // 911TURBOHP, Racing Red and White
    {39, 61, 6},     // 911TURBO, Rainforest Green
    {19, 60, 4},     // BMWM5, Oxford Green
    {27, 60, 2},     // JAGUAR, Aspen Green
    {45, 60, 3},     // DIABLO, Light Green
    {45, 61, 4},     // DIABLO, Violet
    {48, 60, 6},     // MURCIELAGOHP, Superfast Green
    {38, 60, 9},     // OPELHP, Lightning Yellow
    {36, 60, 9},     // VAUXHALLHP, Lightning Yellow
    {19, 61, 8},     // BMWM5HP, Alpine White
    {19, 62, 3},     // BMWM5HP, Gold
    {20, 60, 1},     // BMWZ8HP, Classic Stripe
};
