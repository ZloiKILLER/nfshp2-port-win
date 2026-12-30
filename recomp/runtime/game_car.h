// A car of the game's world, as the port reads and moves it: its rigid body, and the few functions of the game's class Car that do it. On the game's thread,
// with its context there (g_pc_ctx).
#pragma once
#include <cmath>
#include <cstring>

#include "car_motion.h"
#include "hw.h"
#include "pcmenu.h"

namespace car {

inline float real(u32 at) { const u32 word = LW(at); float f; memcpy(&f, &word, 4); return f; }
inline void set_real(u32 at, float f) { u32 word; memcpy(&word, &f, 4); SW(at, word); }
inline Vec3 vector(u32 at) { return {real(at), real(at + 4), real(at + 8)}; }
inline void set_vector(u32 at, Vec3 v) { set_real(at, v.x), set_real(at + 4, v.y), set_real(at + 8, v.z); }
inline Axes axes(u32 at) { return {vector(at), vector(at + 16), vector(at + 32)}; }                // of a matrix of four rows of four
inline bool points_somewhere(u32 a) { return a % 4 == 0 && a >= 0x100000 && a < EXT_BASE + g_ext_size; }       // (the game's heap goes on past 32 MB: ps2.h)

// RigidBody
enum : u32 { BODY_CENTRE = 16, BODY_AXES = 32, BODY_MOMENTUM = 96, BODY_SPIN = 112, BODY_SPEED = 144, BODY_MASS = 280, BODY_MASS_UNDER_1 = 284 };

class GameCar {
public:
    enum Driver : u32 { NOBODY = 0, COMPUTER = 2, TRAFFIC = 3 };                    // Car::TheControlMode
    enum Mover : u32 { RAILS = 2, MELLOW = 4, POLICE = 5, BELT = 6 };               // Car::TheMovementMode. MELLOW has a body as a player's car has
    // STATE: its CarState, with STEERING, SteeringAngle, and GEAR, CurrentGear, 0 reverse; TYRES: the burst ones, a bit each; FLASHED: Car::ForceHeadlightsOn, and HEADLIGHTS what comes of it
    enum : u32 { STATE = 64, PLACE = 96, STEERING = 934, GEAR = 968, LIGHTS = 2056, FLASHED = 2096, HEADLIGHTS = 2100, SOUND = 2132, TYRES = 0x84c };

    GameCar(u32 at = 0) : at_(at) {}
    operator u32() const { return at_; }

    u32 info() const { return LW(at_ + 20); }                   // its DriverInfo
    u32 controller() const { return LW(at_ + 40); }
    Driver driver() const { return (Driver)LW(at_ + 32); }
    Mover mover() const { return (Mover)LW(at_ + 36); }
    u32 thing() const { return LW(at_ + 52); }                  // its DynamicCollisionBody: what a Contact names
    u32 model() const { return LW(LW(at_ + 16)); }
    u32 skin() const { return LB(LW(at_ + 16) + 5); }
    u32 lights() const { return LW(at_ + LIGHTS) & 3; }
    void set_lights(u32 lights) const { SW(at_ + LIGHTS, lights); }
    Vec3 place() const { return vector(at_ + PLACE); }

    // ---- what its driver does, as others see and hear it. The brake lights burn by its CarDriver's Brake, 0 to 1, the reverse light by the gear. A car that
    // nobody drives has a CarDriver too, and does what that says; but its front wheels (1/65536 of a turn) stand straight after every step of the world, as the
    // computer's do: they are turned after it, and CarState::CalculateWheelMatrices puts them so
    int16_t steering() const { return (int16_t)LH(at_ + STEERING); }
    float brake() const { const u32 d = at_the_wheel(); return d ? real(d + BRAKE) : 0; }
    bool in_reverse() const { return !LW(at_ + GEAR); }
    void steer(int16_t angle) const { if (angle != steering()) SH(at_ + STEERING, (u16)angle), pc_call(0x1c0ef0, at_ + STATE); }
    void brake(float how_hard) const { if (const u32 d = at_the_wheel()) set_real(d + BRAKE, how_hard); }
    void reverse(bool on) const
    {
        if (on) SW(at_ + GEAR, 0);
        else if (in_reverse()) SW(at_ + GEAR, 1);
    }
    bool flashes() const { return LW(at_ + HEADLIGHTS); }
    void flash(bool on) const { SW(at_ + FLASHED, on); }
    bool honks() const { const u32 s = LW(at_ + SOUND); return points_somewhere(s) && (pc_call(0x18d800, s) & 255); }        // BaseCarSound::IsHonking
    void honk(bool on) const { if (const u32 s = LW(at_ + SOUND); points_somewhere(s)) pc_call(on ? 0x18d780 : 0x18d7c0, s); }        // StartHonkHorn, StopHonkHorn
    u32 burst_tyres() const { return LB(at_ + TYRES) & 15; }
    void burst_tyres(u32 which) const
    {
        const u32 has = LB(at_ + TYRES);
        if (which & ~has) pc_call(0x135040, at_, which & ~has);                             // Car::TriggerTireBlowOut
        else if (!which && has) pc_call(0x135120, at_);                                     // FixBlownTires
    }

    // Its rigid body; 0: it has none, or not one to be written into. The car's two ways to it must lead to the same, and that must weigh something and be where
    // the car's own copy of its centre is
    u32 body() const
    {
        const u32 mover = LW(at_ + 48), thing = this->thing();
        if (!points_somewhere(mover) || !points_somewhere(thing)) return 0;
        const u32 body = LW(thing + 96);
        if (body != LW(mover + 8) || body % 16 || !points_somewhere(body)) return 0;
        const float mass = real(body + BODY_MASS), one = mass * real(body + BODY_MASS_UNDER_1);
        const bool weighs = mass > 0.01f && mass < 1000 && one > 0.99f && one < 1.01f;
        return weighs && length(vector(body + BODY_CENTRE) - vector(at_ + 80)) < 5 ? body : 0;
    }

    static Pose of_body(u32 body) { return {vector(body + BODY_CENTRE), vector(body + BODY_SPEED), axes(body + BODY_AXES), vector(body + BODY_SPIN)}; }
    // As it is now. Without a body (the traffic on its rails, a police car as the game drives it) by the car's own place, which is off the centre by what its type
    // says, along its axes; and it has no spin
    Pose pose() const
    {
        if (const u32 body = mover() == POLICE ? 0 : this->body()) return of_body(body);
        Pose p;
        p.speed = vector(at_ + 112), p.axes = axes(at_ + 144);
        const Vec3 off = off_centre();
        p.place = place() - (p.axes.ahead * off.x + p.axes.side * off.y + p.axes.up * off.z);
        return p;
    }

    // Its body put there (RigidBody::SetState): the car's own fields are copies the world's step makes of it. SetState works the momentum out by the speed. The
    // spin of a pose is its momentum and not its speed, so it is written after it; and the step moves a body by the speed worked out at the end of the
    // step before, so that is written as well
    void put(const Pose &p) const
    {
        const u32 body = this->body();
        if (!body) return;
        enum : u32 { AT = 0, MATRIX = 16, SPEED = 80, TURNING = 96, ALL = 112 };
        const u32 words = below_the_stack();
        for (u32 w = 0; w < ALL; w += 4) SW(words + w, 0);
        set_vector(words + AT, p.place), set_vector(words + SPEED, p.speed);
        set_vector(words + MATRIX, p.axes.ahead), set_vector(words + MATRIX + 16, p.axes.side), set_vector(words + MATRIX + 32, p.axes.up), set_real(words + MATRIX + 60, 1);
        pc_call(0x19cc88, body, words + AT, words + MATRIX, words + SPEED, words + TURNING);
        set_vector(body + BODY_SPIN, p.spin), set_vector(body + BODY_SPEED, p.speed);
    }
    // Put down where it was not, standing: Car::ResetToPosition, whose speed goes in f12
    void put_down(const Pose &p) const
    {
        const u32 where = below_the_stack();
        set_vector(where, p.place + off_centre()), SW(where + 12, 0);
        const double heading = std::atan2(p.axes.ahead.y, p.axes.ahead.x) / 6.283185307179586;
        float &speed = g_pc_ctx->f[12].f;
        const float kept = speed;
        speed = 0;
        pc_call(0x132eb8, at_, where, (u32)std::lround(heading * 65536) & 0xffff);
        speed = kept;
    }
    void find_on_the_road() const { pc_call(0x2087f8, at_ + 2016, at_ + PLACE); }                 // TrackPathCoordinate::UpdatePosition: its lap, its place
    void paint(u32 skin) const { if (skin != this->skin()) pc_call(0x11e588, at_, skin); }        // Car::SwitchSkin
    void set_mover(Mover m) const { pc_call(0x131618, at_, m); }                                  // Car::SetMovementMode
    // Car::SetControlMode. The computer may have put it on the belt, where it goes by itself and the belt writes into the computer's controller. The one a car
    // without a driver has is far smaller, so with nobody at the wheel it is taken off the belt too, or what lies behind that is spoiled
    void set_driver(Driver d) const
    {
        pc_call(0x131410, at_, d);
        if (d == NOBODY && mover() == BELT) set_mover(MELLOW);
    }

private:
    enum : u32 { BRAKE = 536 };                                 // CarDriver
    u32 at_;
    u32 at_the_wheel() const { const u32 driver = LW(at_ + 44); return points_somewhere(driver) ? driver : 0; }
    Vec3 off_centre() const { const u32 type = LW(at_ + 12); return type ? vector(type + 272) : Vec3{}; }
    static u32 below_the_stack() { return (g_pc_ctx->r[29].w[0] - 0x180) & ~15u; }                // free while the game waits for us; pc_call leaves it alone
};

}   // namespace car
