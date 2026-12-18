// Made by tools/recomp/make_hoodcam.py from the cars' bodies: the hood camera of each car (pcsettings.cpp).
// Lag: metres behind the middle (ahead is negative), Height: metres above the ground, Angle: down, 65536 a turn,
// Lens: across a 4:3 picture, 65536 a turn (a wider picture keeps the 4:3 height).
struct HoodCam { const char *car; float lag, height; int angle, lens; };
static const HoodCam kHoodCams[] = {
    {"4DR_SEDAN02", -0.350f, 1.154f, 700, 13020},   // foot 1.00 m ahead, 0.74 m up
    {"4DR_SEDAN", -0.450f, 1.227f, 700, 13020},     // foot 1.10 m ahead, 0.83 m up
    {"911TURBO", -0.550f, 1.082f, 692, 14309},      // foot 0.90 m ahead, 0.72 m up; own: 0.30 m back, +0.00 m, 3.8 deg down, 95 deg across 16:9
    {"AMBULANCE", -1.350f, 1.606f, 700, 13020},     // foot 2.00 m ahead, 0.99 m up
    {"BARCHETTA", 0.050f, 1.158f, 700, 13020},     // foot 0.60 m ahead, 0.78 m up
    {"BMWM5COP", -0.650f, 1.175f, 692, 13775},      // foot 1.10 m ahead, 0.82 m up; own: 0.40 m back, +0.00 m, 3.8 deg down, 92 deg across 16:9
    {"BMWM5", -0.650f, 1.166f, 692, 13775},         // foot 1.10 m ahead, 0.82 m up; own: 0.40 m back, +0.00 m, 3.8 deg down, 92 deg across 16:9
    {"BMWZ8", -0.150f, 1.101f, 692, 13076},         // foot 0.50 m ahead, 0.78 m up; own: 0.30 m back, +0.00 m, 3.8 deg down, 88 deg across 16:9
    {"BUS", 0.000f, 0.000f, -1, 0},           // no hood (foot 2.97 m up, roof 3.21 m)
    {"CARRERAGT", -0.350f, 1.071f, 700, 13020},     // foot 1.00 m ahead, 0.71 m up
    {"CHALLENGE", -0.450f, 1.083f, 700, 13020},     // foot 1.10 m ahead, 0.70 m up
    {"CL55AMG", -0.350f, 1.225f, 700, 13020},       // foot 1.00 m ahead, 0.83 m up
    {"CLK_GTR", -0.400f, 1.076f, 700, 13020},       // foot 1.05 m ahead, 0.67 m up
    {"CORVETTECOP", 0.200f, 1.203f, 700, 13020},   // foot 0.45 m ahead, 0.81 m up
    {"CORVETTE", 0.200f, 1.203f, 700, 13020},      // foot 0.45 m ahead, 0.81 m up
    {"COUPE", -0.350f, 1.145f, 700, 13020},         // foot 1.00 m ahead, 0.75 m up
    {"CROWNVIC", -0.450f, 1.168f, 700, 13020},      // foot 1.10 m ahead, 0.75 m up
    {"DIABLO", -0.600f, 1.059f, 700, 13020},        // foot 1.25 m ahead, 0.68 m up
    {"ELISE", -0.150f, 1.011f, 700, 13020},         // foot 0.80 m ahead, 0.61 m up
    {"F50", -0.350f, 1.080f, 700, 13020},           // foot 1.00 m ahead, 0.69 m up
    {"FIRETRUCK", 0.000f, 0.000f, -1, 0},     // no hood (foot 2.00 m up, roof 2.27 m)
    {"HATCHBACK02", -0.250f, 1.255f, 700, 13020},   // foot 0.90 m ahead, 0.77 m up
    {"HATCHBACK", -0.350f, 1.211f, 700, 13020},     // foot 1.00 m ahead, 0.70 m up
    {"HOLDEN", -0.700f, 1.212f, 692, 15216},        // foot 1.05 m ahead, 0.86 m up; own: 0.30 m back, +0.00 m, 3.8 deg down, 100 deg across 16:9
    {"JAGUAR", -0.500f, 1.121f, 1420, 14850},        // foot 0.85 m ahead, 0.73 m up; own: 0.30 m back, +0.00 m, 7.8 deg down, 98 deg across 16:9
    {"LAMBOCOP", -0.850f, 1.237f, 692, 18277},      // foot 0.90 m ahead, 0.84 m up; own: 0.00 m back, +0.00 m, 3.8 deg down, 116 deg across 16:9
    {"MCLARENLM", -0.750f, 1.093f, 692, 16715},     // foot 0.80 m ahead, 0.73 m up; own: 0.00 m back, +0.00 m, 3.8 deg down, 108 deg across 16:9
    {"MCLAREN", -0.750f, 1.093f, 692, 16715},       // foot 0.80 m ahead, 0.73 m up; own: 0.00 m back, +0.00 m, 3.8 deg down, 108 deg across 16:9
    {"MINIVAN", -0.800f, 1.292f, 700, 13020},       // foot 1.45 m ahead, 0.78 m up
    {"MURCIELAGO", -0.850f, 1.237f, 692, 18277},    // foot 0.90 m ahead, 0.84 m up; own: 0.00 m back, +0.00 m, 3.8 deg down, 116 deg across 16:9
    {"MUSTANGCOP", -0.650f, 1.224f, 692, 15216},    // foot 0.90 m ahead, 0.81 m up; own: 0.20 m back, +0.00 m, 3.8 deg down, 100 deg across 16:9
    {"MUSTANG", -0.650f, 1.224f, 692, 15216},       // foot 0.90 m ahead, 0.81 m up; own: 0.20 m back, +0.00 m, 3.8 deg down, 100 deg across 16:9
    {"OPEL", -0.450f, 1.072f, 692, 16335},          // foot 0.90 m ahead, 0.63 m up; own: 0.40 m back, +0.00 m, 3.8 deg down, 106 deg across 16:9
    {"PANELVAN", -1.250f, 1.438f, 700, 13020},      // foot 1.90 m ahead, 0.92 m up
    {"PARCELVAN", -1.350f, 2.367f, 700, 13020},     // foot 2.00 m ahead, 1.41 m up
    {"PICKUP", -0.750f, 1.245f, 700, 13020},        // foot 1.40 m ahead, 0.75 m up
    {"SPIDER", -0.650f, 1.224f, 1693, 17100},        // foot 1.00 m ahead, 0.76 m up; own: 0.30 m back, +0.00 m, 9.3 deg down, 110 deg across 16:9
    {"SUV", -0.600f, 1.458f, 700, 13020},           // foot 1.25 m ahead, 0.98 m up
    {"TAXI02", -0.350f, 1.154f, 700, 13020},        // foot 1.00 m ahead, 0.74 m up
    {"TAXI", -0.450f, 1.227f, 700, 13020},          // foot 1.10 m ahead, 0.83 m up
    {"TS50", -0.500f, 1.299f, 692, 15216},          // foot 1.00 m ahead, 0.87 m up; own: 0.45 m back, +0.02 m, 3.8 deg down, 100 deg across 16:9
    {"VANQUISH", -0.050f, 1.213f, 700, 13020},      // foot 0.70 m ahead, 0.83 m up
    {"VAUXHALL", -0.450f, 1.072f, 692, 16335},      // foot 0.90 m ahead, 0.63 m up; own: 0.40 m back, +0.00 m, 3.8 deg down, 106 deg across 16:9
    {"VIPERGTS", -0.200f, 1.193f, 601, 16146},      // foot 0.25 m ahead, 0.86 m up; own: 0.00 m back, +0.00 m, 3.3 deg down, 105 deg across 16:9
};
