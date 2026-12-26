// The game's sound driver as a part of the port.
//
// On the PS2 the driver is a program of its own, EA's MultiStream 5.2 (STREAM.IRX), and runs on the second processor, the IOP. The game
// sends it packets of commands ("play sound 5 on channel 12") and reads back what the channels do; the driver speaks to the sound chip.
// Here the same driver is C++ (sound_driver.cpp): a packet is a plain call, done when it returns, and the driver's own clock, 60 times a
// second, is counted in the sound itself. The packets, the answers and what the chip is told are the PS2 driver's.
//
// The PS2's driver itself, translated from its machine code, on an emulated second processor (iop.h), is still there:
// sound_driver=0 in hp2.ini.
#pragma once
#include "ps2.h"

void sound_driver_start();      // the game has loaded STREAM.IRX
bool sound_driver_on();         // ... and this driver runs (false: the PS2's does, or none)
// a packet: `ssize` bytes at `ee_send` in the game's memory, the answer's first `rsize` bytes go to `ee_recv`
void sound_driver_call(u32 fno, u32 ee_send, u32 ssize, u32 ee_recv, u32 rsize);
// the game's data into the driver's memory (sceSifSetDma): the pieces of music and speech it has read, the banks of sounds
void sound_driver_data(u32 to, u32 ee_from, u32 size);
// 1/60 second of sound has gone to the output (spu2.cpp calls it, on the output's thread)
void sound_driver_tick();
