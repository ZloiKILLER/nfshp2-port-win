// The game's physics and bWare's maths as named C++ in place of the generated code, with the EE's own arithmetic (eefloat.h): the same
// operations of the VU0 and the FPU as the retail function, in the same order and with the same operands first (the EE's product is not
// the same both ways round), each rounded and clamped as the generated code does it, so the results are the same bits. Names are the game's own (STABS of the retail, src/reference/ccc/functions.cpp); bVector3 and its operators are bWare's, kept as
// the four lanes the VU0 works on, the pad lane included, since the retail functions carry it through their stores.
//
// A replacement is exact for everything after it: the memory it writes (its locals on the stack among it) and the registers it leaves,
// set at its end as the retail function leaves them. HP2_NATIVECODE=0 turns all of them off (the generated code runs); HP2_HOTCHECK=1 runs
// each one, then the generated code from the same state, and counts where memory or registers differ. tools/recomp/native_stand.py
// checks them against the generated code on millions of made-up inputs without the game.
#include "ps2.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

typedef ee_v4f v4;

v4 lq(u32 a)
{
    u128 q = LQ(a);
    v4 v;
    memcpy(&v, &q, 16);
    return v;
}

void sq(u32 a, v4 v)
{
    u128 q;
    memcpy(&q, &v, 16);
    SQ(a, q);
}

u128 bits(v4 v)
{
    u128 q;
    memcpy(&q, &v, 16);
    return q;
}

v4 splat(float f) { return v4{f, f, f, f}; }

// four lanes from the bits of four, so that a NaN's payload goes through untouched
v4 lanes(float x, float y, float z, float w)
{
    u32 u[4];
    memcpy(&u[0], &x, 4), memcpy(&u[1], &y, 4), memcpy(&u[2], &z, 4), memcpy(&u[3], &w, 4);
    v4 v;
    memcpy(&v, u, 16);
    return v;
}

// VMUL and VADD: four lanes, each clamped as the VU0 puts it into a register (vf_put)
v4 vmul(v4 a, v4 b) { return ee_clamp4(ee_mul4(a, b)); }
v4 vadd(v4 a, v4 b) { return ee_clamp4(ee_add4(a, b)); }

// ---- bWare's bVector3 maths, as inlined into the retail functions ----

// bLength: VMUL.xyz t, v, v; VADDy.x d, t, t; VADDz.x d, d, t; QMFC2; MTC1; SQRT.S
struct Length {
    v4 squares;  // t: the lanes x, y, z (VMUL.xyz leaves the register's w)
    float sum;   // d.x
    float result;
};

Length bLength(v4 v)
{
    Length l;
    l.squares = vmul(v, v);
    l.sum = vadd(l.squares, splat(l.squares[1]))[0];
    l.sum = vadd(splat(l.sum), splat(l.squares[2]))[0];
    l.result = ee_sqrt(l.sum);
    return l;
}

// bCross(dest, v1, v2) = v1 x v2: VOPMULA.xyz ACC, v1, v2; VOPMSUB.xyz d, v2, v1. ACC is not clamped (VU_vopmula), the result's lanes
// are (vf_set); its w is v1's, the register it is made in
struct Cross {
    v4 acc;     // x, y, z
    v4 result;  // x, y, z; w = v1.w
};

Cross bCross(v4 v1, v4 v2)
{
    Cross x;
    x.acc = v4{ee_mul(v1[1], v2[2]), ee_mul(v1[2], v2[0]), ee_mul(v1[0], v2[1]), 0.0f};
    x.result = lanes(fclamp(ee_msub(x.acc[0], v2[1], v1[2])), fclamp(ee_msub(x.acc[1], v2[2], v1[0])),
                     fclamp(ee_msub(x.acc[2], v2[0], v1[1])), v1[3]);
    return x;
}

// ---- RigidBody ----

const u32 kForceAccumulator = 0xf0, kMomentAccumulator = 0x100;  // RigidBody's members (src/reference/ccc/types.cpp)

// void RigidBody::ApplyForce(bVector3 *force, bVector3 *r), 0x19cd90: the force at the point r from the centre, each capped
// (1200 for the force, 100 for its moment) and added to the accumulators
void RigidBody_ApplyForce(Ctx &c)
{
    const u32 self = c.r[4].w[0], force = c.r[5].w[0], r = c.r[6].w[0];
    const u32 sp = c.r[29].w[0] - 32;  // the frame: vForce at 0, vMoment at 16

    // bVector3 vForce(*force);
    v4 vForce = lq(force);
    sq(sp, vForce);
    // float fMag = bLength(force);
    float fMag = bLength(lq(force)).result;
    // if (fMag > 1200.0f) vForce *= 1200.0f / fMag;
    if (EE_LT(1200.0f, fMag)) {
        vForce = vmul(lq(sp), splat(ee_div(1200.0f, fMag)));
        sq(sp, vForce);
    }
    // ForceAccumulator += vForce;
    vForce = lq(sp);
    sq(self + kForceAccumulator, vadd(lq(self + kForceAccumulator), vForce));

    // bVector3 vMoment; bCross(&vMoment, r, force);
    const v4 vForceAgain = lq(force), vR = lq(r);
    const Cross cross = bCross(vR, vForceAgain);
    sq(sp + 16, cross.result);
    // fMag = bLength(&vMoment);
    v4 vMoment = lq(sp + 16);
    const Length length = bLength(vMoment);
    fMag = length.result;
    // if (fMag > 100.0f) vMoment *= 100.0f / fMag;
    const bool capped = EE_LT(100.0f, fMag);
    float scale = 0.0f;
    if (capped) {
        scale = ee_div(100.0f, fMag);
        vMoment = vmul(vMoment, splat(scale));
        sq(sp + 16, vMoment);
        vMoment = lq(sp + 16);
    }
    // MomentAccumulator += vMoment;
    const v4 sum = vadd(lq(self + kMomentAccumulator), vMoment);
    sq(self + kMomentAccumulator, sum);

    // what the retail function leaves in the registers
    c.vf[1].q = bits(sum);
    c.vf[2].q = bits(lanes(length.squares[0], length.squares[1], length.squares[2], cross.result[3]));
    c.vf[3].q = bits(vMoment);
    for (int i = 0; i < 3; i++) c.vacc.f[i] = cross.acc[i];
    // v0: QMFC2 of d, which holds the force's y, z, w from the cross product's load; MFC1 of the scale over its low 64 bits
    c.r[2].q = bits(lanes(length.sum, vForceAgain[1], vForceAgain[2], vForceAgain[3]));
    c.f[0].f = fMag;
    if (capped) {
        c.f[0].f = scale;
        c.r[2].d[0] = (u64)(s64)(s32)c.f[0].u;
    }
    c.r[1].d[0] = 0x42c80000u;  // at: LUI of 100.0f
    c.f[1].f = 100.0f;
    c.fcr31 = capped ? (c.fcr31 | FCR31_C) : (c.fcr31 & ~FCR31_C);
}

// ---- the FPU's registers and memory as floats, by their bits ----

float fl(u32 u)
{
    float f;
    memcpy(&f, &u, 4);
    return f;
}

u32 ub(float f)
{
    u32 u;
    memcpy(&u, &f, 4);
    return u;
}

float lwf(u32 a) { return fl(LW(a)); }
void swf(u32 a, float f) { SW(a, ub(f)); }
u32 cond(u32 fcr, bool c) { return c ? (fcr | FCR31_C) : (fcr & ~FCR31_C); }
u64 sext(u32 w) { return (u64)(s64)(s32)w; }

// ---- Wheel ----

const u32 kWheelWI = 12, kWheelMomentOfInertia = 36, kWheelCarMatrix = 176, kWheelAppliedTorque = 264, kWheelGroundForce = 276;
const u32 kWheelInfoRadius = 12;

// void Wheel::ModifyGroundForce(bVector2 *acc), 0x1a4e88: the ground force along the wheel corrected by the car's own acceleration
//   float x = CarMatrix.v0.x * acc->x + CarMatrix.v1.x * acc->y;
//   float acc_diff = (AppliedTorque - GroundForce.x * WI->Radius) / MomentOfInertia * WI->Radius - x;
//   GroundForce.x += acc_diff * MomentOfInertia / WI->Radius;
void Wheel_ModifyGroundForce(Ctx &c)
{
    const u32 self = c.r[4].w[0], acc = c.r[5].w[0];
    const u32 wi = LW(self + kWheelWI);
    const float ground = lwf(self + kWheelGroundForce), radius = lwf(wi + kWheelInfoRadius);
    const float torque = lwf(self + kWheelAppliedTorque), inertia = lwf(self + kWheelMomentOfInertia);
    const float ax = lwf(acc + 0), ay = lwf(acc + 4);
    const float m0 = lwf(self + kWheelCarMatrix + 0), m1 = lwf(self + kWheelCarMatrix + 16);  // CarMatrix.v0.x, v1.x
    float acc_diff = ee_sub(torque, ee_mul(ground, radius));
    acc_diff = ee_div(acc_diff, inertia);
    const float x1 = ee_mul(m1, ay), x = ee_add(ee_mul(m0, ax), x1);
    acc_diff = ee_sub(ee_mul(acc_diff, radius), x);
    const float correction = ee_div(ee_mul(acc_diff, inertia), radius);
    const float result = ee_add(ground, correction);
    swf(self + kWheelGroundForce, result);
    // what the retail function leaves in the registers
    c.r[2].d[0] = sext(wi);
    c.f[0].f = correction, c.f[1].f = x1, c.f[2].f = x, c.f[3].f = result;
    c.f[4].f = radius, c.f[5].f = ax, c.f[6].f = ay, c.f[7].f = inertia;
}

// ---- DriveTarget ----

const u32 kDriveTargetPoints = 16, kDriveTargetLength = 512;

// void DriveTarget::RecalculateLength(), 0x21dac8: the length of the line through the points, each step bDistance by the VU0
//   Length = 0.0f;
//   for (int i = 1; i <= NumPoints - 1; i++) Length += bDistance(&Points[i - 1], &Points[i]);
void DriveTarget_RecalculateLength(Ctx &c)
{
    const u32 self = c.r[4].w[0];
    const s32 num_points = (s8)LB(self);
    s64 left = (s64)(s32)(num_points - 1);
    c.r[3].d[0] = (u64)(s64)num_points;
    SW(self + kDriveTargetLength, 0);
    if (left <= 0) {
        c.r[2].d[0] = (u64)left;
        return;
    }
    u32 p = self + kDriveTargetPoints + 16;  // &Points[1]
    for (;;) {
        // VSUB.xyzw vf1, Points[i - 1], Points[i]; VMUL.xyz vf1, vf1, vf1; VADDy.x vf2, vf1, vf1; VADDz.x vf2, vf2, vf1
        const v4 b = lq(p), a = lq(p - 16);
        const v4 d = ee_clamp4(ee_sub4(a, b));
        const v4 squares = vmul(d, d);
        const v4 v1 = lanes(squares[0], squares[1], squares[2], d[3]);
        float sum = vadd(v1, splat(v1[1]))[0];
        sum = vadd(splat(sum), splat(v1[2]))[0];
        const v4 v2 = lanes(sum, b[1], b[2], b[3]);
        c.vf[1].q = bits(v1);
        c.vf[2].q = bits(v2);
        c.r[5].q = bits(v2);  // QMFC2
        const float distance = ee_sqrt(sum);
        const float length = ee_add(lwf(self + kDriveTargetLength), distance);
        p += 16;
        left = (s64)(s32)((s32)left - 1);
        swf(self + kDriveTargetLength, length);
        c.r[2].d[0] = (u64)left, c.r[3].d[0] = sext(p), c.f[0].f = length, c.f[1].f = distance;
        if (left == 0) return;
        if (g_irq_pending) {  // where the generated loop takes them
            ps2_take_interrupts(c);
            left = (s64)c.r[2].d[0], p = c.r[3].w[0];
        }
    }
}

// ---- bWare's bMath ----

const float kAngleToRadians = fl(0x38c90fdb), kThreeHalvesPi = fl(0x4096cbe4), kTwoPi = fl(0x40c90fdb), kHalfPi = fl(0x3fc90fdb),
            kPi = fl(0x40490fdb);
const float kSin3 = fl(0x3e2aaaab), kSin5 = fl(0x3c088889), kSin7 = fl(0x39500d01), kSin9 = fl(0x3638ef1d);
const float kRadiansToAngle = fl(0x4622f983);
const float kATanEpsilon = fl(0x38d1b717);  // 0.0001f

// float bSin(bAngle angle), 0x25a540: the angle in radians folded into -pi/2..pi/2, then sin by its series to the ninth power
void bSin_angle(Ctx &c)
{
    const u32 angle = c.r[4].w[0] & 0xffff;
    c.r[4].d[0] = angle;
    float a = ee_mul((float)(s32)angle, kAngleToRadians);
    float flip_sign = 1.0f;
    bool folded = EE_LE(kThreeHalvesPi, a);
    if (folded) {
        a = ee_sub(a, kTwoPi);
    } else {
        folded = EE_LE(kHalfPi, a);
        if (folded) {
            flip_sign = -1.0f;
            a = ee_sub(a, kPi);
        }
    }
    const float a2 = ee_mul(a, a), a3 = ee_mul(a, a2), a5 = ee_mul(a3, a2), a7 = ee_mul(a5, a2), a9 = ee_mul(a7, a2);
    const float t3 = ee_mul(a3, kSin3), t5 = ee_mul(a5, kSin5), t7 = ee_mul(a7, kSin7), t9 = ee_mul(a9, kSin9);
    const float result_sin = ee_add(ee_sub(ee_add(ee_sub(a, t3), t5), t7), t9);
    c.r[1].d[0] = 0x3f800000u;  // LUI of 1.0f
    c.f[0].f = ee_mul(result_sin, flip_sign), c.f[1].f = t9, c.f[2].f = t5, c.f[3].f = t7;
    c.f[4].f = kSin3, c.f[5].f = kSin5, c.f[6].f = kSin7, c.f[7].f = kSin9, c.f[8].f = a, c.f[9].f = flip_sign;
    c.fcr31 = cond(c.fcr31, folded);
}

// float bSin(float angle), 0x25a5e0: bSin((bAngle)(angle * 65536 / 2pi))
void bSin_radians(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 16;
    const u64 ra = c.r[31].d[0];
    SD(sp, ra);
    c.f[12].f = ee_mul(c.f[12].f, kRadiansToAngle);
    FPR w;
    FPL_cvt_w_s(c, w, c.f[12], w);
    c.f[0] = w;
    c.r[4].d[0] = w.u & 0xffff;
    c.r[29].d[0] = sext(sp), c.r[31].d[0] = 0x25a600;
    bSin_angle(c);
    c.r[31].d[0] = LD(sp);
    c.r[29].d[0] = sext(sp + 16);
}

}  // namespace

void F_0025a748(Ctx &c);  // bAngle bASin(float)

namespace {

// bAngle bATan(float x, float y), 0x25a890: the angle of (x, y). The smaller side over the hypotenuse goes to bASin, 16384 less it
// when y is the larger; the signs give the quadrant
void bATan(Ctx &c)
{
    const float x = c.f[12].f, y = c.f[13].f;
    c.f[3].u = 0;
    const float zero = c.f[3].f;
    const u32 sp = c.r[29].w[0] - 48;  // accurate_angle at 0, s0 at 16, ra at 32
    u8 *frame = host(sp);
    PSD(frame + 16, c.r[16].d[0]);
    PSD(frame + 32, c.r[31].d[0]);
    c.r[29].d[0] = sext(sp);
    u64 quad = EE_LT(x, zero) ? 1 : 0;
    const bool y_negative = EE_LT(y, zero);
    if (y_negative) quad ^= 3;
    c.r[16].d[0] = quad;
    const float abs_y = std::fabs(y), abs_x = std::fabs(x);
    bool f = EE_LT(abs_y, abs_x);
    c.f[1].f = abs_y, c.f[0].f = abs_x;
    if (f) {
        // float sin_angle = 0; if (0.0001f < y*y + x*x && y != 0) sin_angle = bAbs(y) / bSqrt(y*y + x*x);
        const float xx = ee_mul(x, x), yy = ee_mul(y, y), r = ee_add(yy, xx);
        c.f[0].f = r, c.f[1].f = yy, c.f[2].f = kATanEpsilon;
        c.f[12].u = c.f[3].u;
        f = EE_LT(kATanEpsilon, r);
        if (f) {
            f = EE_EQ(y, zero);
            if (!f) {
                c.f[1].f = std::fabs(y);
                c.f[0].f = ee_sqrt(r);
                c.f[12].f = ee_div(c.f[1].f, c.f[0].f);
            }
        }
        c.fcr31 = cond(c.fcr31, f);
        c.r[31].d[0] = 0x25a91c;
        F_0025a748(c);  // accurate_angle = bASin(sin_angle)
        PSH(frame + 0, (u16)c.r[2].w[0]);
    } else {
        // float cos_angle = 0; if (0.0001f < y*y + x*x && x != 0) cos_angle = bAbs(x) / bSqrt(y*y + x*x);
        const float yy = ee_mul(y, y), xx = ee_mul(x, x), r = ee_add(yy, xx);
        c.f[0].f = r, c.f[1].f = xx, c.f[2].f = kATanEpsilon;
        c.f[13].u = c.f[3].u;
        f = EE_LT(kATanEpsilon, r);
        if (f) {
            f = EE_EQ(x, c.f[13].f);
            if (!f) {
                c.f[1].f = std::fabs(x);
                c.f[0].f = ee_sqrt(r);
                c.f[13].f = ee_div(c.f[1].f, c.f[0].f);
            }
        }
        c.fcr31 = cond(c.fcr31, f);
        c.f[12].u = c.f[13].u;
        c.r[31].d[0] = 0x25a968;
        F_0025a748(c);  // accurate_angle = bACos(cos_angle) = 16384 - bASin(cos_angle)
        c.r[3].d[0] = (u64)((s64)(s32)(16384 - c.r[2].w[0]) & 0xffff);
        PSH(frame + 0, (u16)c.r[3].w[0]);
    }
    quad = c.r[16].d[0];
    if (quad == 0) {
        c.r[2].d[0] = PLH(frame + 0);  // accurate_angle
    } else {
        u64 v;
        if (quad == 3) {
            v = sext(0u - (u32)PLH(frame + 0));  // -accurate_angle
        } else if (quad == 1) {
            c.r[3].d[0] = PLH(frame + 0);
            v = sext(0x8000u - c.r[3].w[0]);  // 0x8000 - accurate_angle
        } else {
            v = sext((u32)PLH(frame + 0) - 0x8000u);  // accurate_angle - 0x8000
        }
        c.r[2].d[0] = v & 0xffff;
    }
    c.r[31].d[0] = PLD(frame + 32);
    c.r[16].d[0] = PLD(frame + 16);
    c.r[29].d[0] = sext(sp + 48);
}

}  // namespace

void F_00126088(Ctx &c);  // float fDeterminant(bMatrix4 *)

namespace {

// one element of the inverse: scale * (t1 - t2 + t3 - t4 - t5 + t6) for the signs of src/AcidFXE.cpp, each t a product (a * b) * c of
// three of the matrix's elements in the order they are written there (the EE's product is not the same both ways round)
struct Cofactor {
    float m[16];  // s as it was read
    float p[6];   // the products
    float sum;
};

Cofactor cofactor(u32 s, const int (*t)[3], const int *sign)
{
    Cofactor k;
    for (int i = 0; i < 16; i++) k.m[i] = lwf(s + 4 * i);
    for (int i = 0; i < 6; i++) k.p[i] = ee_mul(ee_mul(k.m[t[i][0]], k.m[t[i][1]]), k.m[t[i][2]]);
    k.sum = ee_sub(k.p[0], k.p[1]);
    for (int i = 2; i < 6; i++) k.sum = sign[i] > 0 ? ee_add(k.sum, k.p[i]) : ee_sub(k.sum, k.p[i]);
    return k;
}

// S(r, c) is element 4r + c
#define T(r0, c0, r1, c1, r2, c2) {4 * (r0) + (c0), 4 * (r1) + (c1), 4 * (r2) + (c2)}
const int kInverseTerms[16][6][3] = {
    {T(1, 2, 2, 3, 3, 1), T(1, 3, 2, 2, 3, 1), T(1, 3, 2, 1, 3, 2), T(1, 1, 2, 3, 3, 2), T(1, 2, 2, 1, 3, 3), T(1, 1, 2, 2, 3, 3)},
    {T(0, 3, 2, 2, 3, 1), T(0, 2, 2, 3, 3, 1), T(0, 3, 2, 1, 3, 2), T(0, 1, 2, 3, 3, 2), T(0, 2, 2, 1, 3, 3), T(0, 1, 2, 2, 3, 3)},
    {T(0, 2, 1, 3, 3, 1), T(0, 3, 1, 2, 3, 1), T(0, 3, 1, 1, 3, 2), T(0, 1, 1, 3, 3, 2), T(0, 2, 1, 1, 3, 3), T(0, 1, 1, 2, 3, 3)},
    {T(0, 3, 1, 2, 2, 1), T(0, 2, 1, 3, 2, 1), T(0, 3, 1, 1, 2, 2), T(0, 1, 1, 3, 2, 2), T(0, 2, 1, 1, 2, 3), T(0, 1, 1, 2, 2, 3)},
    {T(1, 3, 2, 2, 3, 0), T(1, 2, 2, 3, 3, 0), T(1, 3, 2, 0, 3, 2), T(1, 0, 2, 3, 3, 2), T(1, 2, 2, 0, 3, 3), T(1, 0, 2, 2, 3, 3)},
    {T(0, 2, 2, 3, 3, 0), T(0, 3, 2, 2, 3, 0), T(0, 3, 2, 0, 3, 2), T(0, 0, 2, 3, 3, 2), T(0, 2, 2, 0, 3, 3), T(0, 0, 2, 2, 3, 3)},
    {T(0, 3, 1, 2, 3, 0), T(0, 2, 1, 3, 3, 0), T(0, 3, 1, 0, 3, 2), T(0, 0, 1, 3, 3, 2), T(0, 2, 1, 0, 3, 3), T(0, 0, 1, 2, 3, 3)},
    {T(0, 2, 1, 3, 2, 0), T(0, 3, 1, 2, 2, 0), T(0, 3, 1, 0, 2, 2), T(0, 0, 1, 3, 2, 2), T(0, 2, 1, 0, 2, 3), T(0, 0, 1, 2, 2, 3)},
    {T(1, 1, 2, 3, 3, 0), T(1, 3, 2, 1, 3, 0), T(1, 3, 2, 0, 3, 1), T(1, 0, 2, 3, 3, 1), T(1, 1, 2, 0, 3, 3), T(1, 0, 2, 1, 3, 3)},
    {T(0, 3, 2, 1, 3, 0), T(0, 1, 2, 3, 3, 0), T(0, 3, 2, 0, 3, 1), T(0, 0, 2, 3, 3, 1), T(0, 1, 2, 0, 3, 3), T(0, 0, 2, 1, 3, 3)},
    {T(0, 1, 1, 3, 3, 0), T(0, 3, 1, 1, 3, 0), T(0, 3, 1, 0, 3, 1), T(0, 0, 1, 3, 3, 1), T(0, 1, 1, 0, 3, 3), T(0, 0, 1, 1, 3, 3)},
    {T(0, 3, 1, 1, 2, 0), T(0, 1, 1, 3, 2, 0), T(0, 3, 1, 0, 2, 1), T(0, 0, 1, 3, 2, 1), T(0, 1, 1, 0, 2, 3), T(0, 0, 1, 1, 2, 3)},
    {T(1, 2, 2, 1, 3, 0), T(1, 1, 2, 2, 3, 0), T(1, 2, 2, 0, 3, 1), T(1, 0, 2, 2, 3, 1), T(1, 1, 2, 0, 3, 2), T(1, 0, 2, 1, 3, 2)},
    {T(0, 1, 2, 2, 3, 0), T(0, 2, 2, 1, 3, 0), T(0, 2, 2, 0, 3, 1), T(0, 0, 2, 2, 3, 1), T(0, 1, 2, 0, 3, 2), T(0, 0, 2, 1, 3, 2)},
    {T(0, 2, 1, 1, 3, 0), T(0, 1, 1, 2, 3, 0), T(0, 2, 1, 0, 3, 1), T(0, 0, 1, 2, 3, 1), T(0, 1, 1, 0, 3, 2), T(0, 0, 1, 1, 3, 2)},
    {T(0, 1, 1, 2, 2, 0), T(0, 2, 1, 1, 2, 0), T(0, 2, 1, 0, 2, 1), T(0, 0, 1, 2, 2, 1), T(0, 1, 1, 0, 2, 2), T(0, 0, 1, 1, 2, 2)},
};
#undef T
// the signs of t3..t6 (t1 is +, t2 is -)
const int kInverseSigns[16][6] = {
    {1, -1, 1, -1, -1, 1}, {1, -1, -1, 1, 1, -1}, {1, -1, 1, -1, -1, 1}, {1, -1, -1, 1, 1, -1},
    {1, -1, -1, 1, 1, -1}, {1, -1, 1, -1, -1, 1}, {1, -1, -1, 1, 1, -1}, {1, -1, 1, -1, -1, 1},
    {1, -1, 1, -1, -1, 1}, {1, -1, -1, 1, 1, -1}, {1, -1, 1, -1, -1, 1}, {1, -1, -1, 1, 1, -1},
    {1, -1, -1, 1, 1, -1}, {1, -1, 1, -1, -1, 1}, {1, -1, -1, 1, 1, -1}, {1, -1, 1, -1, -1, 1},
};

// void fInvertMatrix(bMatrix4 *d, bMatrix4 *s), 0x126220: the inverse by cofactors over fDeterminant, element by element, each read
// from s after the ones before it are written (d may be s)
void fInvertMatrix(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 48;  // s0 at 0, s1 at 16, ra at 32
    u8 *frame = host(sp);
    PSD(frame + 16, c.r[17].d[0]);
    PSD(frame + 0, c.r[16].d[0]);
    PSD(frame + 32, c.r[31].d[0]);
    c.r[17].d[0] = c.r[4].d[0];
    c.r[16].d[0] = c.r[5].d[0];
    c.r[4].d[0] = c.r[16].d[0];
    c.r[29].d[0] = sext(sp), c.r[31].d[0] = 0x126240;
    F_00126088(c);  // fDeterminant(s)
    const u32 s = c.r[16].w[0], d = c.r[17].w[0];
    const float first_m10 = lwf(s + 40);
    const float scale = ee_div(1.0f, c.f[0].f);
    Cofactor k = {};
    for (int e = 0; e < 16; e++) {
        k = cofactor(s, kInverseTerms[e], kInverseSigns[e]);
        swf(d + 4 * e, ee_mul(scale, k.sum));
    }
    // what the retail function leaves in the registers: those of the last element, S(3, 3)
    c.r[1].d[0] = 0x3f800000u;  // LUI of 1.0f
    c.f[0].f = k.sum, c.f[1].f = k.p[5], c.f[2].f = k.p[2], c.f[3].f = k.p[1], c.f[4].f = k.p[3], c.f[5].f = k.p[4];
    c.f[6].f = k.m[8], c.f[7].f = k.m[9], c.f[8].f = k.m[10], c.f[9].f = k.m[4], c.f[10].f = k.m[5];  // S(2, 0..2), S(1, 0..1)
    c.f[11].f = ee_mul(scale, k.sum);
    c.f[12].f = first_m10;
    c.r[31].d[0] = PLD(frame + 32);
    c.r[17].d[0] = PLD(frame + 16);
    c.r[16].d[0] = PLD(frame + 0);
    c.r[29].d[0] = sext(sp + 48);
}

// ---- Integrable and PhysicsSystem: one Euler step ----

u64 ld(u32 a) { return LD(a); }

// a virtual call as the game's compiler makes it: the vtable's entry is this's adjustment (a halfword) and the function. The vtable and
// the function go into the registers the retail code has them in (rvt, rfn), a0 = this adjusted, ra = where the call returns
void vcall(Ctx &c, u32 vt, u32 self, u32 entry, u32 ret, int rvt = 3, int rfn = 2)
{
    const u32 fn = LW(vt + entry + 4);
    c.r[rvt].d[0] = sext(vt);
    c.r[4].d[0] = sext(self + (u32)(s32)(s16)LH(vt + entry));
    c.r[rfn].d[0] = sext(fn);
    c.r[31].d[0] = ret;
    ps2_call(c, fn);
}

const u32 kIntegrableGetSize = 16, kIntegrableGetStatePointer = 24, kIntegrableGetDerivative = 40;  // vtable entries

// void Integrable::IntegrateEuler(float timestep), 0x136e58: the state moved along its derivative for one step
//   float deriv[100]; int n = GetSize(); GetDerivative(deriv); float *state = GetStatePointer();
//   for (int i = 0; i < n; i++) state[i] += deriv[i] * timestep;
void Integrable_IntegrateEuler(Ctx &c)
{
    const u32 self = c.r[4].w[0];
    const u32 sp = c.r[29].w[0] - 464;  // deriv at 0
    SD(sp + 416, c.r[17].d[0]), SD(sp + 400, c.r[16].d[0]), SW(sp + 448, c.f[20].u), SD(sp + 432, c.r[31].d[0]);
    c.r[29].d[0] = sext(sp);
    c.r[16].d[0] = c.r[4].d[0];
    c.f[20].u = c.f[12].u;
    vcall(c, LW(self), self, kIntegrableGetSize, 0x136e88);
    const s64 n = (s64)c.r[2].d[0];
    c.r[17].d[0] = (u64)n;
    c.r[5].d[0] = c.r[29].d[0];
    vcall(c, LW(self), self, kIntegrableGetDerivative, 0x136ea4);
    vcall(c, LW(self), self, kIntegrableGetStatePointer, 0x136eb8);
    c.r[31].d[0] = ld(sp + 432);
    if (n > 0) {
        u32 state = c.r[2].w[0], deriv = sp;
        s64 left = n;
        float x, s;
        for (;;) {
            x = lwf(deriv);
            left = (s64)(s32)((u32)left - 1);
            s = lwf(state);
            deriv += 4;
            x = ee_mul(x, c.f[20].f);
            s = ee_add(s, x);
            swf(state, s);
            state += 4;
            if (left == 0) break;
            if (g_irq_pending) {  // where the generated loop takes them
                c.r[2].d[0] = sext(state), c.r[3].d[0] = sext(deriv), c.r[4].d[0] = (u64)left, c.f[0].f = s, c.f[1].f = x;
                ps2_take_interrupts(c);
                state = c.r[2].w[0], deriv = c.r[3].w[0], left = (s64)c.r[4].d[0];
            }
        }
        c.r[2].d[0] = sext(state), c.r[3].d[0] = sext(deriv), c.r[4].d[0] = (u64)left, c.f[0].f = s, c.f[1].f = x;
    }
    c.r[17].d[0] = ld(sp + 416), c.r[16].d[0] = ld(sp + 400), c.f[20].u = LW(sp + 448);
    c.r[29].d[0] = sext(sp + 464);
}

const u32 kComponentNext = 0, kComponentVtable = 8, kComponentGetSize = 16, kComponentGetState = 24;  // PhysicsComponent
const u32 kPhysicsSystemVtable = 12, kPhysicsSystemComputeAuxiliaries = 16;
}  // namespace

void F_0019c670(Ctx &c);  // float *PhysicsSystem::GetDerivative(float *)

namespace {

// void PhysicsSystem::IntegrateEuler(float timestep), 0x19c290: each component's state moved along its part of the derivative
//   float deriv[140]; int offset = 0; GetDerivative(deriv);
//   for (PhysicsComponent *pc = ComponentList.GetHead(); pc != ComponentList.EndOfList(); pc = pc->GetNext()) {
//       int size = pc->GetSize(); float *state = pc->GetState();
//       for (int i = 0; i < size; i++) state[i] += timestep * deriv[offset + i];
//       offset += size;
//   }
//   ComputeAuxiliaries();
void PhysicsSystem_IntegrateEuler(Ctx &c)
{
    const u32 self = c.r[4].w[0];
    const u32 sp = c.r[29].w[0] - 656;  // deriv at 0
    SD(sp + 608, c.r[19].d[0]), SW(sp + 640, c.f[20].u), SD(sp + 592, c.r[18].d[0]), SD(sp + 560, c.r[16].d[0]);
    SD(sp + 624, c.r[31].d[0]), SD(sp + 576, c.r[17].d[0]);
    c.r[29].d[0] = sext(sp);
    c.r[5].d[0] = c.r[29].d[0];
    c.r[19].d[0] = c.r[4].d[0];  // s3 = this, the list's end
    c.f[20].u = c.f[12].u;
    c.r[18].d[0] = 0;  // s2 = offset
    c.r[31].d[0] = 0x19c2c0;
    F_0019c670(c);  // GetDerivative(deriv)
    c.r[16].d[0] = sext(LW(self + kComponentNext));  // s0 = the component
    if (c.r[16].d[0] != c.r[19].d[0]) {
        c.r[3].d[0] = sext(LW(c.r[16].w[0] + kComponentVtable));
        for (;;) {
            const u32 pc = c.r[16].w[0];
            vcall(c, c.r[3].w[0], pc, kComponentGetSize, 0x19c2e0);
            const s64 size = (s64)c.r[2].d[0];
            c.r[17].d[0] = (u64)size;
            vcall(c, LW(pc + kComponentVtable), pc, kComponentGetState, 0x19c2f8);
            const u32 offset = c.r[18].w[0];
            c.r[3].d[0] = sext(offset << 2);
            c.r[5].d[0] = c.r[2].d[0];
            c.r[7].d[0] = sext(sp + (offset << 2));
            c.r[6].d[0] = 0;
            c.r[4].d[0] = sext(LW(pc + kComponentNext));
            c.r[3].d[0] = sext(offset + (u32)size);
            if (size > 0) {
                u32 state = c.r[5].w[0], deriv = c.r[7].w[0];
                s64 i = 0;
                float x, s;
                for (;;) {
                    x = lwf(deriv);
                    i = (s64)(s32)((u32)i + 1);
                    s = lwf(state);
                    deriv += 4;
                    x = ee_mul(c.f[20].f, x);
                    const bool more = i < size;
                    s = ee_add(s, x);
                    swf(state, s);
                    state += 4;
                    if (!more) break;
                    if (g_irq_pending) {
                        c.r[2].d[0] = 1, c.r[5].d[0] = sext(state), c.r[6].d[0] = (u64)i, c.r[7].d[0] = sext(deriv);
                        c.f[0].f = x, c.f[1].f = s;
                        ps2_take_interrupts(c);
                        state = c.r[5].w[0], i = (s64)c.r[6].d[0], deriv = c.r[7].w[0];
                    }
                }
                c.r[2].d[0] = 0, c.r[5].d[0] = sext(state), c.r[6].d[0] = (u64)i, c.r[7].d[0] = sext(deriv);
                c.f[0].f = x, c.f[1].f = s;
            }
            c.r[18].d[0] = c.r[3].d[0];
            c.r[16].d[0] = c.r[4].d[0];  // pc = pc->GetNext()
            if (c.r[16].d[0] == c.r[19].d[0]) break;
            c.r[3].d[0] = sext(LW(c.r[16].w[0] + kComponentVtable));
            if (g_irq_pending) ps2_take_interrupts(c);
        }
    }
    vcall(c, LW(self + kPhysicsSystemVtable), self, kPhysicsSystemComputeAuxiliaries, 0x19c374, 2, 3);
    c.r[31].d[0] = ld(sp + 624), c.r[19].d[0] = ld(sp + 608), c.r[18].d[0] = ld(sp + 592), c.r[17].d[0] = ld(sp + 576);
    c.r[16].d[0] = ld(sp + 560), c.f[20].u = LW(sp + 640);
    c.r[29].d[0] = sext(sp + 656);
}

// ---- Mellovator ----

// Mellovator's members (work/natpilot/w2/mello_head.h, from the STABS)
const u32 kMelloBody = 12, kMelloCTI = 16, kMelloTC = 20, kMelloWW = 24, kMelloWheelForce = 104, kMelloBrakeLocked = 184,
          kMelloGroundNormal = 224, kMelloRPM = 288, kMelloCurrentGear = 292, kMelloThrottle = 296, kMelloBrake = 300,
          kMelloCurrentBoost = 312, kMelloTorqueCurve = 336, kMelloEngineBraking = 356;
const u32 kBodyPosition = 16, kBodyR = 32, kBodyVelocity = 144;  // RigidBody: State.X, State.R, Velocity
const u32 kCTICenterOfGravity = 272, kCTIWheelPosition = 288, kCTIFinalDrive1 = 636, kCTIGearRatios = 656, kCTIIdleRPM = 688;
}  // namespace

void F_0011b300(Ctx &c);  // void eMulVector(bVector3 *, bMatrix4 *, bVector3 *)
void F_00152070(Ctx &c);  // float TopologyCoordinate::GetElevation(bVector3 *, TerrainType *, bVector3 *, bool *)
void F_0018f838(Ctx &c);  // float Table::GetValue(float)
void F_0018f9f0(Ctx &c);  // float Graph::GetValue(float)

namespace {

void vput(Ctx &c, int d, u32 mask, v4 v) { vf_put(c.vf[d], mask, v); }
v4 vget(const Ctx &c, int s) { return vf_get(c.vf[s]); }
// LUI at, hi; MTC1 at, f
void lui_mtc1(Ctx &c, int f, u32 bits)
{
    c.r[1].d[0] = sext(bits);
    c.f[f].u = bits;
}

// void Mellovator::GetGroundHeightAndWheelPos(bVector3 *pWheelPosInWorldSpace, float *groundz), 0x21add8: each wheel's mount point
// in the world, the ground's height under it and its normal
//   for (int i = 0; i < 4; i++) {
//       bVector3 wheelpos_car = -CTI->CenterOfGravity + CTI->Wheels[i].Position;
//       eMulVector(&pWheelPosInWorldSpace[i], &pBody->State.R, &wheelpos_car);
//       pWheelPosInWorldSpace[i] += pBody->State.X;
//       groundz[i] = TC->GetElevation(&pWheelPosInWorldSpace[i], 0, &GroundNormal[i], 0);
//   }
void Mellovator_GetGroundHeightAndWheelPos(Ctx &c)
{
    const u32 self = c.r[4].w[0], pos = c.r[5].w[0];
    const u32 sp = c.r[29].w[0] - 176;  // wheelpos_car at 0, -CenterOfGravity at 16
    SD(sp + 144, c.r[23].d[0]), SD(sp + 112, c.r[21].d[0]), SD(sp + 96, c.r[20].d[0]), SD(sp + 80, c.r[19].d[0]);
    SD(sp + 64, c.r[18].d[0]), SD(sp + 160, c.r[31].d[0]), SD(sp + 128, c.r[22].d[0]), SD(sp + 48, c.r[17].d[0]);
    SD(sp + 32, c.r[16].d[0]);
    c.r[29].d[0] = sext(sp);
    c.r[23].d[0] = c.r[5].d[0];  // s7 = pWheelPosInWorldSpace
    c.r[21].d[0] = c.r[6].d[0];  // s5 = groundz
    c.r[19].d[0] = 0;            // s3 = i
    c.r[18].d[0] = c.r[4].d[0];  // s2 = this
    u32 body = LW(self + kMelloBody);
    c.r[22].d[0] = sext(LW(self + kMelloTC));     // s6 = TC
    c.r[20].d[0] = sext(body + kBodyPosition);     // s4 = car_position
    for (;;) {
        const u32 i = c.r[19].w[0];
        const u32 cti = LW(self + kMelloCTI), wheel = cti + (i << 5), wp = pos + (i << 4);
        c.r[3].d[0] = sext(cti);
        c.vf[1].q = LQ(cti + kCTICenterOfGravity);
        vput(c, 1, 15, ee_sub4(vget(c, 0), vget(c, 1)));  // VSUB vf1, vf0, vf1
        c.r[2].d[0] = sext(wheel);
        c.r[17].d[0] = sext(i << 4);
        SQ(sp + 16, c.vf[1].q);
        c.r[16].d[0] = sext(wp);
        c.vf[2].q = LQ(wheel + kCTIWheelPosition);
        c.vf[1].q = LQ(sp + 16);
        vput(c, 1, 15, ee_add4(vget(c, 1), vget(c, 2)));
        c.r[5].d[0] = sext(body + kBodyR);
        SQ(sp, c.vf[1].q);
        c.r[4].d[0] = c.r[16].d[0], c.r[6].d[0] = c.r[29].d[0], c.r[31].d[0] = 0x21ae64;
        F_0011b300(c);  // eMulVector(&pWheelPosInWorldSpace[i], &pBody->State.R, &wheelpos_car)
        c.vf[2].q = LQ(wp);
        c.vf[1].q = LQ(c.r[20].w[0]);
        vput(c, 2, 15, ee_add4(vget(c, 2), vget(c, 1)));
        c.r[17].d[0] = sext(c.r[17].w[0] + kMelloGroundNormal);
        SQ(wp, c.vf[2].q);
        c.r[5].d[0] = c.r[16].d[0];
        c.r[7].d[0] = sext(c.r[18].w[0] + c.r[17].w[0]);
        c.r[4].d[0] = c.r[22].d[0], c.r[6].d[0] = 0, c.r[8].d[0] = 0, c.r[31].d[0] = 0x21ae90;
        F_00152070(c);  // TC->GetElevation(&pWheelPosInWorldSpace[i], 0, &GroundNormal[i], 0)
        c.r[2].d[0] = sext((c.r[19].w[0] << 2) + c.r[21].w[0]);
        c.r[19].d[0] = sext(c.r[19].w[0] + 1);
        c.r[3].d[0] = (s64)c.r[19].d[0] < 4;
        SW(c.r[2].w[0], c.f[0].u);
        if (!c.r[3].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
        body = LW(self + kMelloBody);
    }
    c.r[31].d[0] = ld(sp + 160), c.r[23].d[0] = ld(sp + 144), c.r[22].d[0] = ld(sp + 128), c.r[21].d[0] = ld(sp + 112);
    c.r[20].d[0] = ld(sp + 96), c.r[19].d[0] = ld(sp + 80), c.r[18].d[0] = ld(sp + 64), c.r[17].d[0] = ld(sp + 48);
    c.r[16].d[0] = ld(sp + 32);
    c.r[29].d[0] = sext(sp + 176);
}

// float *Mellovator::GetDerivative(float *deriv), 0x21a680: each wheel's spin-up: the engine's torque on the driven (rear) wheels
// through the gearbox, braking against the wheel's spin, the ground pushing back through the tyre; boost raises the torque and lowers
// that push on the driven wheels
//   for (int i = 0; i < 4; i++) {
//       float torque = 0.0f;
//       if (!BrakeLocked[i]) {
//           if (i >= 2) {
//               float fRpm = RPM / CurrentBoost;
//               float engine_torque = Throttle * TorqueCurve.GetValue(fRpm) - (1.0f - Throttle) * EngineBraking.GetValue(fRpm);
//               if (Throttle < 0.05f && RPM == CTI->Engine.IdleRPM) engine_torque = 0.0f;
//               torque = engine_torque * CTI->DriveTrain.FinalDrive[1] * (CTI->DriveTrain.GearRatios[CurrentGear] * 0.5f);
//           }
//           float braking_torque = Brake * (bMin(State.ww[i], 20.0f) * -0.5f);
//           float fTorqueCoeff = 1.0f, fForceBoost = 1.25f;
//           if (1.0f < CurrentBoost) {
//               fTorqueCoeff = 1.0f + (CurrentBoost - 1.0f) * 3.0f;
//               fForceBoost *= 1.0f + (CurrentBoost - 1.0f) * 2.5f;
//           }
//           float fForceFeedback = MellowForceFeedbackGraph.GetValue(bLength(&pBody->Velocity));
//           if (i >= 2) fForceFeedback /= fTorqueCoeff * fForceBoost;
//           torque = torque * fTorqueCoeff + braking_torque - WheelForce[i].x * fForceFeedback;
//       }
//       deriv[i] = torque * 124.99999f;
//   }
//   return deriv;
void Mellovator_GetDerivative(Ctx &c)
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    const u32 sp = c.r[29].w[0] - 176;
    SD(sp + 96, c.r[22].d[0]), SD(sp + 0, c.r[16].d[0]), SW(sp + 160, c.f[24].u), SD(sp + 80, c.r[21].d[0]);
    SD(sp + 64, c.r[20].d[0]), SD(sp + 48, c.r[19].d[0]), SD(sp + 16, c.r[17].d[0]), SD(sp + 112, c.r[31].d[0]);
    SD(sp + 32, c.r[18].d[0]), SW(sp + 152, c.f[23].u), SW(sp + 144, c.f[22].u), SW(sp + 136, c.f[21].u), SW(sp + 128, c.f[20].u);
    c.r[29].d[0] = sext(sp);
    c.r[22].d[0] = c.r[5].d[0];                    // s6 = deriv
    c.r[16].d[0] = c.r[4].d[0];                    // s0 = this
    c.r[21].d[0] = 0;                              // s5 = 4 * i
    c.r[20].d[0] = c.r[22].d[0];                   // s4 = &deriv[i]
    c.r[19].d[0] = sext(self + kMelloBrakeLocked);  // s3 = &BrakeLocked[i]
    c.r[17].d[0] = 0;                              // s1 = i
    lui_mtc1(c, 24, 0x41a00000);                   // 20.0f
    for (;;) {
        c.r[2].d[0] = sext(LW(c.r[19].w[0]));
        c.f[23].u = 0;  // torque
        c.r[18].d[0] = (s64)c.r[17].d[0] < 2;
        if (c.r[2].d[0] == 0) {
            c.r[2].d[0] = sext(self + c.r[21].w[0]);
            if (c.r[18].d[0] == 0) {
                // the engine: fRpm in f20, TorqueCurve's value in f21, EngineBraking's in f0
                c.f[20].u = LW(self + kMelloRPM);
                c.r[4].d[0] = sext(self + kMelloTorqueCurve);
                c.f[0].u = LW(self + kMelloCurrentBoost);
                c.f[20].f = ee_div(c.f[20].f, c.f[0].f);
                c.f[12].u = c.f[20].u;
                c.r[31].d[0] = 0x21a708;
                F_0018f838(c);
                c.f[21].u = c.f[0].u;
                c.f[12].u = c.f[20].u;
                c.r[4].d[0] = sext(self + kMelloEngineBraking);
                c.r[31].d[0] = 0x21a718;
                F_0018f838(c);
                c.f[2].u = LW(self + kMelloThrottle);
                lui_mtc1(c, 1, 0x3f800000);
                c.f[3].u = LW(gp - 27300);  // 0.05f
                c.f[21].f = ee_mul(c.f[2].f, c.f[21].f);
                c.f[1].f = ee_sub(c.f[1].f, c.f[2].f);
                c.fcr31 = fcl_lt(c.fcr31, c.f[2].f, c.f[3].f);
                c.f[1].f = ee_mul(c.f[1].f, c.f[0].f);
                c.f[21].f = ee_sub(c.f[21].f, c.f[1].f);
                c.r[3].d[0] = sext(LW(self + kMelloCTI));
                if (c.fcr31 & FCR31_C) {  // at idle with the throttle off: no engine torque
                    c.f[1].u = LW(self + kMelloRPM);
                    c.f[0].u = LW(c.r[3].w[0] + kCTIIdleRPM);
                    c.fcr31 = fcl_eq(c.fcr31, c.f[1].f, c.f[0].f);
                    if (c.fcr31 & FCR31_C) c.f[21].u = c.f[23].u;
                }
                c.r[2].d[0] = sext(LW(self + kMelloCurrentGear));
                const u32 cti = c.r[3].w[0];
                c.f[1].u = LW(cti + kCTIFinalDrive1);
                c.r[2].d[0] = sext(c.r[2].w[0] << 2);
                lui_mtc1(c, 2, 0x3f000000);
                c.r[2].d[0] = sext(cti + c.r[2].w[0]);
                c.f[1].f = ee_mul(c.f[21].f, c.f[1].f);
                c.f[0].u = LW(c.r[2].w[0] + kCTIGearRatios);
                c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
                c.f[23].f = ee_mul(c.f[1].f, c.f[0].f);
                c.r[2].d[0] = sext(self + c.r[21].w[0]);
            }
            // braking: f22; fTorqueCoeff in f21, fForceBoost in f20
            lui_mtc1(c, 1, 0xbf000000);
            c.f[0].u = LW(c.r[2].w[0] + kMelloWW);
            lui_mtc1(c, 21, 0x3f800000);
            c.f[0].u = EE_LT(c.f[0].f, c.f[24].f) ? c.f[0].u : c.f[24].u;  // MIN.S
            c.f[2].u = LW(self + kMelloCurrentBoost);
            c.f[0].f = ee_mul(c.f[0].f, c.f[1].f);
            c.f[1].u = LW(self + kMelloBrake);
            c.f[4].u = c.f[21].u;
            c.fcr31 = fcl_lt(c.fcr31, c.f[21].f, c.f[2].f);
            lui_mtc1(c, 20, 0x3fa00000);
            c.f[22].f = ee_mul(c.f[1].f, c.f[0].f);
            if (c.fcr31 & FCR31_C) {
                c.f[1].f = ee_sub(c.f[2].f, c.f[4].f);
                lui_mtc1(c, 3, 0x40200000);
                c.f[0].f = ee_sub(c.f[2].f, c.f[21].f);
                lui_mtc1(c, 2, 0x40400000);
                c.f[1].f = ee_mul(c.f[1].f, c.f[3].f);
                c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
                c.f[1].f = ee_add(c.f[1].f, c.f[4].f);
                c.f[21].f = ee_add(c.f[0].f, c.f[21].f);
                c.f[20].f = ee_mul(c.f[1].f, c.f[20].f);
            }
            // fForceFeedback by the body's speed: bLength by the VU0
            c.r[2].d[0] = sext(LW(self + kMelloBody));
            c.vf[1].q = LQ(c.r[2].w[0] + kBodyVelocity);
            vput(c, 1, 0xe, ee_mul4(vget(c, 1), vget(c, 1)));
            vput(c, 2, 0x8, ee_add4(vget(c, 1), vf_splat(c.vf[1].f[1])));
            vput(c, 2, 0x8, ee_add4(vget(c, 2), vf_splat(c.vf[1].f[2])));
            c.r[2].q = c.vf[2].q;
            c.f[12].u = c.r[2].w[0];
            c.f[12].f = ee_sqrt(c.f[12].f);
            c.r[4].d[0] = sext(gp - 16080);  // MellowForceFeedbackGraph
            c.r[31].d[0] = 0x21a830;
            F_0018f9f0(c);
            c.f[2].u = c.f[0].u;
            if (c.r[18].d[0] == 0) {
                c.f[0].f = ee_mul(c.f[21].f, c.f[20].f);
                c.f[2].f = ee_div(c.f[2].f, c.f[0].f);
            }
            c.r[2].d[0] = sext(c.r[17].w[0] << 3);
            c.f[1].f = ee_mul(c.f[23].f, c.f[21].f);
            c.r[2].d[0] = sext(self + c.r[2].w[0]);
            c.f[0].u = LW(c.r[2].w[0] + kMelloWheelForce);
            c.f[1].f = ee_add(c.f[1].f, c.f[22].f);
            c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
            c.f[23].f = ee_sub(c.f[1].f, c.f[0].f);
        }
        c.f[0].u = LW(gp - 27296);  // 124.99999f
        c.r[17].d[0] = sext(c.r[17].w[0] + 1);
        c.r[19].d[0] = sext(c.r[19].w[0] + 4);
        c.r[21].d[0] = sext(c.r[21].w[0] + 4);
        c.f[0].f = ee_mul(c.f[23].f, c.f[0].f);
        c.r[2].d[0] = (s64)c.r[17].d[0] < 4;
        SW(c.r[20].w[0], c.f[0].u);
        c.r[20].d[0] = sext(c.r[20].w[0] + 4);
        if (!c.r[2].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    c.r[2].d[0] = c.r[22].d[0];
    c.r[31].d[0] = ld(sp + 112), c.r[22].d[0] = ld(sp + 96), c.r[21].d[0] = ld(sp + 80), c.r[20].d[0] = ld(sp + 64);
    c.r[19].d[0] = ld(sp + 48), c.r[18].d[0] = ld(sp + 32), c.r[17].d[0] = ld(sp + 16), c.r[16].d[0] = ld(sp + 0);
    c.f[24].u = LW(sp + 160), c.f[23].u = LW(sp + 152), c.f[22].u = LW(sp + 144), c.f[21].u = LW(sp + 136), c.f[20].u = LW(sp + 128);
    c.r[29].d[0] = sext(sp + 176);
}

const u32 kMelloSuspensionPosition = 40, kMelloSuspensionVelocity = 56, kMelloSuspensionForce = 72, kMelloTouchingGround = 88,
          kMelloGroundPenetration = 200, kMelloDesiredGear = 308, kMelloRestLoad = 320, kMelloShiftUpRPM = 376,
          kMelloShiftDownRPM = 412;
const u32 kCTIWheelRadius = 300, kCTISuspension = 560, kCTIDriveTrain = 624, kCTIEngine = 688;  // Wheels[i].Radius, 32 bytes each
const u32 kDriveTrainFinalDrive1 = 12, kDriveTrainNumGears = 24, kDriveTrainGearRatios = 32, kEngineMaxRPM = 8;
const u32 kSuspProgression = 0, kSuspStiffness = 4, kSuspDamping = 8, kSuspSwayBarStiffness = 16, kSuspBumpStop = 20;  // 32 bytes
const u32 kSwayBarTable = 0x31c158;  // int SwayBarTable[4] = {1, 0, 3, 2}

}  // namespace

void F_0021ab10(Ctx &c);  // void Mellovator::ComputeSuspensionForces() (hooked: the native one below)
void F_0021add8(Ctx &c);  // void Mellovator::GetGroundHeightAndWheelPos(bVector3 *, float *) (hooked)
void F_0021a8c0(Ctx &c);  // int GetGearNumber(Gear): gear - 1

namespace {

// void Mellovator::ComputeAuxiliaries(), 0x21a8c8: the suspension, the brakes' locking, the engine's speed and the automatic gearbox
//   ComputeSuspensionForces();
//   for (long i = 0; i < 4; i++) {
//       if (0.95f < Brake && bAbs(State.ww[i]) < 30.0f) { BrakeLocked[i] = 1; State.ww[i] = 0.0f; }
//       if (Brake < 0.2f) BrakeLocked[i] = 0;
//   }
//   float drivetrain = dti->FinalDrive[1] * (State.ww[2] + State.ww[3]) * 4.774652f;  // the driven wheels' rad/s to rpm
//   float engine_rpm = drivetrain * dti->GearRatios[CurrentGear];
//   if (DesiredGear == AUTOMATIC) {
//       if (CurrentGear < FIRST_GEAR) CurrentGear = FIRST_GEAR;
//       while (GetGearNumber(CurrentGear) < dti->NumGears && ShiftUpRPM[CurrentGear] < engine_rpm)
//           { CurrentGear++; engine_rpm = drivetrain * dti->GearRatios[CurrentGear]; }
//       while (GetGearNumber(CurrentGear) > 1 && engine_rpm < ShiftDownRPM[CurrentGear])
//           { CurrentGear--; engine_rpm = drivetrain * dti->GearRatios[CurrentGear]; }
//   } else if (DesiredGear == REVERSE) { CurrentGear = REVERSE; engine_rpm = drivetrain * dti->GearRatios[CurrentGear]; }
//   RPM = engine_rpm held between ei->IdleRPM and ei->MaxRPM;
void Mellovator_ComputeAuxiliaries(Ctx &c)
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    const u32 sp = c.r[29].w[0] - 112;
    SD(sp + 0, c.r[16].d[0]), SD(sp + 80, c.r[31].d[0]), SD(sp + 64, c.r[20].d[0]), SD(sp + 48, c.r[19].d[0]);
    SD(sp + 32, c.r[18].d[0]), SD(sp + 16, c.r[17].d[0]), SW(sp + 104, c.f[21].u), SW(sp + 96, c.f[20].u);
    c.r[29].d[0] = sext(sp);
    c.r[16].d[0] = c.r[4].d[0];
    c.r[31].d[0] = 0x21a8f4;
    F_0021ab10(c);  // ComputeSuspensionForces()
    const u32 cti = LW(self + kMelloCTI);
    c.r[6].d[0] = sext(cti);
    c.r[7].d[0] = sext(self + kMelloWW);
    c.r[9].d[0] = sext(LW(self + kMelloCurrentGear));
    c.r[5].d[0] = sext(self + kMelloBrakeLocked);
    c.r[8].d[0] = sext(LW(self + kMelloDesiredGear));
    c.r[10].d[0] = 1;
    c.f[4].u = LW(gp - 27292);  // 0.95f
    c.r[4].d[0] = 0;            // i, a long
    lui_mtc1(c, 3, 0x41f00000);  // 30.0f
    c.f[2].u = LW(gp - 27288);  // 0.2f
    c.f[1].u = LW(self + kMelloBrake);
    for (;;) {
        c.fcr31 = fcl_lt(c.fcr31, c.f[4].f, c.f[1].f);
        if (c.fcr31 & FCR31_C) {  // hard on the brake: a slow wheel locks
            c.r[2].d[0] = sext(c.r[4].w[0] << 2);
            c.r[3].d[0] = sext(c.r[7].w[0] + c.r[2].w[0]);
            c.f[0].u = LW(c.r[3].w[0]);
            c.f[0].f = std::fabs(c.f[0].f);
            c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[3].f);
            c.r[2].d[0] = sext(c.r[5].w[0] + c.r[2].w[0]);
            if (c.fcr31 & FCR31_C) {
                SW(c.r[3].w[0], 0);
                SW(c.r[2].w[0], c.r[10].w[0]);
                c.f[1].u = LW(self + kMelloBrake);
            }
        }
        c.fcr31 = fcl_lt(c.fcr31, c.f[1].f, c.f[2].f);
        if (c.fcr31 & FCR31_C) {  // off the brake: unlocked
            c.r[2].d[0] = sext(c.r[4].w[0] << 2);
            c.r[2].d[0] = sext(c.r[5].w[0] + c.r[2].w[0]);
            SW(c.r[2].w[0], 0);
        }
        c.r[4].d[0] = c.r[4].d[0] + 1;
        c.r[2].d[0] = (s64)c.r[4].d[0] < 4;
        c.r[17].d[0] = sext(cti + kCTIDriveTrain);  // dti
        if (!c.r[2].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    // drivetrain in f21, engine_rpm in f20
    const u32 dti = c.r[17].w[0];
    c.f[2].u = LW(self + kMelloWW + 12);
    c.f[1].u = LW(self + kMelloWW + 8);
    c.r[2].d[0] = sext(c.r[9].w[0] << 2);
    c.f[0].u = LW(dti + kDriveTrainFinalDrive1);
    c.r[4].d[0] = sext(cti + kCTIGearRatios);
    c.f[1].f = ee_add(c.f[1].f, c.f[2].f);
    c.f[3].u = LW(gp - 27284);  // 4.774652f
    c.r[2].d[0] = sext(c.r[4].w[0] + c.r[2].w[0]);
    c.r[20].d[0] = sext(cti + kCTIEngine);  // ei
    c.f[2].u = LW(c.r[2].w[0]);
    c.r[3].d[0] = (u64)(s64)-1;
    c.f[0].f = ee_mul(c.f[0].f, c.f[1].f);
    c.f[21].f = ee_mul(c.f[0].f, c.f[3].f);
    c.f[20].f = ee_mul(c.f[21].f, c.f[2].f);
    if (c.r[8].d[0] == c.r[3].d[0]) {  // AUTOMATIC
        const bool below_first = (s64)c.r[9].d[0] < 2;
        c.r[2].d[0] = 2;
        if (below_first) SW(self + kMelloCurrentGear, 2);  // FIRST_GEAR
        c.r[19].d[0] = c.r[4].d[0];                       // &dti->GearRatios
        c.r[18].d[0] = sext(self + kMelloShiftUpRPM);
        for (bool first = true;; first = false) {  // up
            if (!first) {
                c.r[3].d[0] = sext(c.r[2].w[0] << 2);
                SW(self + kMelloCurrentGear, c.r[2].w[0]);
                c.r[3].d[0] = sext(c.r[19].w[0] + c.r[3].w[0]);
                c.f[0].u = LW(c.r[3].w[0]);
                c.f[20].f = ee_mul(c.f[21].f, c.f[0].f);
            }
            c.r[4].d[0] = sext(LW(self + kMelloCurrentGear));
            c.r[31].d[0] = 0x21aa14;
            F_0021a8c0(c);  // GetGearNumber(CurrentGear)
            c.r[3].d[0] = sext(LW(c.r[17].w[0] + kDriveTrainNumGears));
            c.r[2].d[0] = (s64)c.r[2].d[0] < (s64)c.r[3].d[0];
            if (!c.r[2].d[0]) break;
            c.r[3].d[0] = sext(LW(self + kMelloCurrentGear));
            c.r[2].d[0] = sext(c.r[3].w[0] << 2);
            c.r[2].d[0] = sext(c.r[18].w[0] + c.r[2].w[0]);
            c.f[0].u = LW(c.r[2].w[0]);
            c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[20].f);
            c.r[2].d[0] = sext(c.r[3].w[0] + 1);
            if (!(c.fcr31 & FCR31_C)) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
        c.r[18].d[0] = sext(c.r[17].w[0] + kDriveTrainGearRatios);
        c.r[17].d[0] = sext(self + kMelloShiftDownRPM);
        for (bool first = true;; first = false) {  // down
            if (!first) {
                c.r[3].d[0] = sext(c.r[2].w[0] << 2);
                SW(self + kMelloCurrentGear, c.r[2].w[0]);
                c.r[3].d[0] = sext(c.r[18].w[0] + c.r[3].w[0]);
                c.f[0].u = LW(c.r[3].w[0]);
                c.f[20].f = ee_mul(c.f[21].f, c.f[0].f);
            }
            c.r[4].d[0] = sext(LW(self + kMelloCurrentGear));
            c.r[31].d[0] = 0x21aa6c;
            F_0021a8c0(c);
            c.r[2].d[0] = (s64)c.r[2].d[0] < 2;
            if (c.r[2].d[0]) break;
            c.r[3].d[0] = sext(LW(self + kMelloCurrentGear));
            c.r[2].d[0] = sext(c.r[3].w[0] << 2);
            c.r[2].d[0] = sext(c.r[17].w[0] + c.r[2].w[0]);
            c.f[0].u = LW(c.r[2].w[0]);
            c.fcr31 = fcl_lt(c.fcr31, c.f[20].f, c.f[0].f);
            c.r[2].d[0] = sext(c.r[3].w[0] - 1);
            if (!(c.fcr31 & FCR31_C)) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
    } else if (c.r[8].d[0] == 0) {  // REVERSE
        c.f[0].u = LW(cti + kCTIGearRatios);
        SW(self + kMelloCurrentGear, 0);
        c.f[20].f = ee_mul(c.f[21].f, c.f[0].f);
    }
    c.f[0].u = LW(c.r[20].w[0]);  // IdleRPM
    c.fcr31 = fcl_lt(c.fcr31, c.f[20].f, c.f[0].f);
    if (c.fcr31 & FCR31_C)
        c.f[20].u = c.f[0].u;
    else {
        c.f[0].u = LW(c.r[20].w[0] + kEngineMaxRPM);
        c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[20].f);
        if (c.fcr31 & FCR31_C) c.f[20].u = c.f[0].u;
    }
    SW(self + kMelloRPM, c.f[20].u);
    c.r[31].d[0] = ld(sp + 80), c.r[20].d[0] = ld(sp + 64), c.r[19].d[0] = ld(sp + 48), c.r[18].d[0] = ld(sp + 32);
    c.r[17].d[0] = ld(sp + 16), c.r[16].d[0] = ld(sp + 0), c.f[21].u = LW(sp + 104), c.f[20].u = LW(sp + 96);
    c.r[29].d[0] = sext(sp + 112);
}

// void Mellovator::ComputeSuspensionForces(), 0x21ab10: each wheel's spring, damper and sway bar from how far the ground is under it
//   bVector3 vWheelPosInWorldSpace[4]; float groundz[4];
//   GetGroundHeightAndWheelPos(vWheelPosInWorldSpace, groundz);
//   for (int i = 0; i < 4; i++) {
//       float f = bDot(&GroundNormal[i], &pBody->State.R.v2);  // the car's up along the ground's
//       float ground_dist = f < 0.001f ? -100.0f : (groundz[i] - vWheelPosInWorldSpace[i].z) / f;
//       float desired_compression = ground_dist + CTI->Wheels[i].Radius;
//       SuspensionInfo *si = &CTI->Suspension[i / 2]; float oldz = SuspensionPosition[i];
//       held between the bump stops: SuspensionPosition, TouchingGround, GroundPenetration (how far past the stop)
//       SuspensionVelocity[i] = (SuspensionPosition[i] - oldz) / bMax(UglyTimestepHack, 0.0001f);
//       float force = 0.0f;
//       if (TouchingGround[i]) {
//           float z = SuspensionPosition[i];
//           force = RestLoad[i] + z * (si->Stiffness * (bMax(z, 0.0f) * si->Progression + 1.0f))
//                 + SuspensionVelocity[i] * si->Damping[SuspensionVelocity[i] <= 0.0f]
//                 + si->SwayBarStiffness * (z - SuspensionPosition[SwayBarTable[i]]);
//           if (force < 0.0f) force = 0.0f;
//       }
//       SuspensionForce[i] = force;
//   }
void Mellovator_ComputeSuspensionForces(Ctx &c)
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    const u32 sp = c.r[29].w[0] - 240;  // vWheelPosInWorldSpace[4] at 0, groundz[4] at 64
    SD(sp + 80, c.r[16].d[0]), SD(sp + 192, c.r[23].d[0]), SD(sp + 176, c.r[22].d[0]), SD(sp + 160, c.r[21].d[0]);
    SD(sp + 144, c.r[20].d[0]), SD(sp + 128, c.r[19].d[0]), SD(sp + 112, c.r[18].d[0]), SD(sp + 96, c.r[17].d[0]);
    SD(sp + 224, c.r[31].d[0]), SD(sp + 208, c.r[30].d[0]);
    c.r[29].d[0] = sext(sp);
    c.r[16].d[0] = c.r[4].d[0];
    c.r[23].d[0] = sext(self + kMelloSuspensionPosition);
    c.r[22].d[0] = sext(self + kMelloSuspensionVelocity);
    c.r[21].d[0] = sext(self + kMelloSuspensionForce);
    c.r[20].d[0] = sext(sp + 64);
    c.r[19].d[0] = sext(self + kMelloTouchingGround);
    c.r[18].d[0] = sext(self + kMelloGroundPenetration);
    c.r[17].d[0] = sext(self + kMelloRestLoad);
    c.r[2].d[0] = 3, c.r[3].d[0] = (u64)(s64)-1;
    for (;;) {  // bVector3's empty constructor, four times
        c.r[2].d[0] = sext(c.r[2].w[0] - 1);
        if (c.r[2].d[0] == c.r[3].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    c.r[4].d[0] = c.r[16].d[0], c.r[5].d[0] = c.r[29].d[0], c.r[6].d[0] = c.r[20].d[0], c.r[31].d[0] = 0x21ab94;
    F_0021add8(c);  // GetGroundHeightAndWheelPos(vWheelPosInWorldSpace, groundz)
    c.r[9].d[0] = c.r[19].d[0];   // &TouchingGround[0]
    c.r[30].d[0] = c.r[17].d[0];  // &RestLoad[0]
    const u32 cti = LW(self + kMelloCTI);
    c.r[19].d[0] = sext(cti);
    c.r[14].d[0] = sext(self + kMelloGroundNormal);  // &GroundNormal[i]
    c.r[25].d[0] = sext(LW(self + kMelloBody));
    c.r[24].d[0] = 1;
    c.f[10].u = LW(gp - 27280);  // 0.001f
    c.r[17].d[0] = c.r[21].d[0];  // &SuspensionForce[i]
    c.f[7].u = LW(gp - 19448);   // UglyTimestepHack
    c.r[15].d[0] = c.r[22].d[0];  // &SuspensionVelocity[i]
    c.f[8].u = LW(gp - 27276);   // 0.0001f
    c.r[6].d[0] = c.r[20].d[0];   // &groundz[i]
    lui_mtc1(c, 9, 0x3f800000);
    c.r[10].d[0] = 0;  // i
    c.r[13].d[0] = c.r[9].d[0];   // &TouchingGround[i]
    c.r[7].d[0] = c.r[23].d[0];   // &SuspensionPosition[i]
    c.r[16].d[0] = 0;             // 4 * i
    c.r[12].d[0] = sext(cti + kCTIWheelRadius);  // &CTI->Wheels[i].Radius
    c.r[11].d[0] = sext(sp + 8);  // &vWheelPosInWorldSpace[i].z
    for (;;) {
        // f = bDot(&GroundNormal[i], &pBody->State.R.v2): VMUL.xyz vf3, vf3, vf2; VADDy.x vf1, vf3, vf3; VADDz.x vf1, vf1, vf3
        c.vf[3].q = LQ(c.r[14].w[0]);
        c.vf[2].q = LQ(c.r[25].w[0] + kBodyR + 32);
        vput(c, 3, 0xe, ee_mul4(vget(c, 3), vget(c, 2)));
        vput(c, 1, 0x8, ee_add4(vget(c, 3), vf_splat(c.vf[3].f[1])));
        vput(c, 1, 0x8, ee_add4(vget(c, 1), vf_splat(c.vf[3].f[2])));
        c.r[2].q = c.vf[1].q;
        c.f[2].u = c.r[2].w[0];
        c.fcr31 = fcl_lt(c.fcr31, c.f[2].f, c.f[10].f);
        c.r[4].d[0] = sext(c.r[10].w[0] << 2);
        if (c.fcr31 & FCR31_C)  // ground_dist in f1
            lui_mtc1(c, 1, 0xc2c80000);  // -100.0f
        else {
            c.f[1].u = LW(c.r[6].w[0]);
            c.r[4].d[0] = c.r[16].d[0];
            c.f[0].u = LW(c.r[11].w[0]);
            c.f[1].f = ee_sub(c.f[1].f, c.f[0].f);
            c.f[1].f = ee_div(c.f[1].f, c.f[2].f);
        }
        // desired_compression in f0, si in a1
        c.r[2].d[0] = sext(c.r[10].w[0] >> 31);
        c.f[0].u = LW(c.r[12].w[0]);
        c.r[2].d[0] = sext(c.r[10].w[0] + c.r[2].w[0]);
        c.r[2].d[0] = sext((u32)((s32)c.r[2].w[0] >> 1));
        c.f[0].f = ee_add(c.f[1].f, c.f[0].f);
        c.r[2].d[0] = sext(c.r[2].w[0] << 5);
        c.r[2].d[0] = sext(c.r[2].w[0] + kCTISuspension);
        const u32 si = c.r[19].w[0] + c.r[2].w[0], off = c.r[4].w[0];
        c.r[5].d[0] = sext(si);
        c.f[2].u = LW(si + kSuspBumpStop + 4);
        c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[2].f);
        c.f[3].u = LW(c.r[7].w[0]);  // oldz
        if (c.fcr31 & FCR31_C) {  // short of the ground
            SW(c.r[7].w[0], c.f[2].u);
            c.r[2].d[0] = sext(c.r[9].w[0] + off);
            c.r[3].d[0] = sext(c.r[18].w[0] + off);
            SW(c.r[2].w[0], 0);
            SW(c.r[3].w[0], 0);
        } else {
            c.f[2].u = LW(si + kSuspBumpStop);
            c.fcr31 = fcl_lt(c.fcr31, c.f[2].f, c.f[0].f);
            c.r[2].d[0] = sext(c.r[9].w[0] + off);
            if (c.fcr31 & FCR31_C) {  // past the stop, into the ground
                c.f[0].f = ee_sub(c.f[0].f, c.f[2].f);
                SW(c.r[7].w[0], c.f[2].u);
                c.r[3].d[0] = sext(c.r[18].w[0] + off);
                SW(c.r[2].w[0], c.r[24].w[0]);
                SW(c.r[3].w[0], c.f[0].u);
            } else {
                SW(c.r[7].w[0], c.f[0].u);
                c.r[3].d[0] = sext(c.r[18].w[0] + off);
                SW(c.r[2].w[0], c.r[24].w[0]);
                SW(c.r[3].w[0], 0);
            }
        }
        // SuspensionVelocity in f5; z in f4; force in f3
        c.f[0].u = LW(c.r[7].w[0]);
        c.f[1].u = EE_GT(c.f[7].f, c.f[8].f) ? c.f[7].u : c.f[8].u;  // MAX.S
        c.r[2].d[0] = sext(LW(c.r[13].w[0]));
        c.f[0].f = ee_sub(c.f[0].f, c.f[3].f);
        c.f[3].u = 0;
        c.f[5].f = ee_div(c.f[0].f, c.f[1].f);
        SW(c.r[15].w[0], c.f[5].u);
        c.f[4].u = LW(c.r[7].w[0]);
        if (c.r[2].d[0] != 0) {  // TouchingGround[i]
            c.f[6].u = c.f[3].u;
            c.f[2].u = LW(si + kSuspProgression);
            c.f[0].u = EE_GT(c.f[4].f, c.f[6].f) ? c.f[4].u : c.f[6].u;
            c.f[1].u = LW(si + kSuspStiffness);
            c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
            c.r[2].d[0] = sext(c.r[30].w[0] + off);
            c.f[2].u = LW(c.r[2].w[0]);  // RestLoad[i]
            c.fcr31 = fcl_le(c.fcr31, c.f[5].f, c.f[6].f);
            c.r[8].d[0] = 0;
            c.f[0].f = ee_add(c.f[0].f, c.f[9].f);
            c.f[1].f = ee_mul(c.f[1].f, c.f[0].f);
            c.f[1].f = ee_mul(c.f[4].f, c.f[1].f);
            c.f[3].f = ee_add(c.f[2].f, c.f[1].f);
            if (c.fcr31 & FCR31_C) c.r[8].d[0] = 4;  // Damping[1]
            c.f[2].u = LW(si + kSuspSwayBarStiffness);
            c.r[4].d[0] = sext(off + kSwayBarTable);
            c.r[3].d[0] = sext(LW(c.r[4].w[0]));
            c.r[2].d[0] = sext(si + kSuspDamping);
            c.r[2].d[0] = sext(c.r[2].w[0] + c.r[8].w[0]);
            c.r[3].d[0] = sext(c.r[3].w[0] << 2);
            c.f[1].u = LW(c.r[2].w[0]);
            c.r[3].d[0] = sext(c.r[23].w[0] + c.r[3].w[0]);
            c.f[0].u = LW(c.r[3].w[0]);
            c.f[1].f = ee_mul(c.f[5].f, c.f[1].f);
            c.f[0].f = ee_sub(c.f[4].f, c.f[0].f);
            c.f[3].f = ee_add(c.f[3].f, c.f[1].f);
            c.f[2].f = ee_mul(c.f[2].f, c.f[0].f);
            c.f[3].f = ee_add(c.f[3].f, c.f[2].f);
            c.fcr31 = fcl_lt(c.fcr31, c.f[3].f, c.f[6].f);
            if (c.fcr31 & FCR31_C) c.f[3].u = c.f[6].u;
        }
        SW(c.r[17].w[0], c.f[3].u);
        c.r[10].d[0] = sext(c.r[10].w[0] + 1);
        c.r[17].d[0] = sext(c.r[17].w[0] + 4);
        c.r[13].d[0] = sext(c.r[13].w[0] + 4);
        c.r[15].d[0] = sext(c.r[15].w[0] + 4);
        c.r[7].d[0] = sext(c.r[7].w[0] + 4);
        c.r[16].d[0] = sext(c.r[16].w[0] + 4);
        c.r[12].d[0] = sext(c.r[12].w[0] + 32);
        c.r[11].d[0] = sext(c.r[11].w[0] + 16);
        c.r[6].d[0] = sext(c.r[6].w[0] + 4);
        c.r[2].d[0] = (s64)c.r[10].d[0] < 4;
        c.r[14].d[0] = sext(c.r[14].w[0] + 16);
        if (!c.r[2].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    c.r[31].d[0] = ld(sp + 224), c.r[30].d[0] = ld(sp + 208), c.r[23].d[0] = ld(sp + 192), c.r[22].d[0] = ld(sp + 176);
    c.r[21].d[0] = ld(sp + 160), c.r[20].d[0] = ld(sp + 144), c.r[19].d[0] = ld(sp + 128), c.r[18].d[0] = ld(sp + 112);
    c.r[17].d[0] = ld(sp + 96), c.r[16].d[0] = ld(sp + 80);
    c.r[29].d[0] = sext(sp + 240);
}

// more of the Mellovator's members, named by their use in ResolveForces
const u32 kMelloWheelSlip = 136, kMelloWheelSliding = 168, kMelloSteering = 304, kMelloBoost = 312, kMelloGrip = 316;
const u32 kBodyAngularVelocity = 160;

}  // namespace

void F_0025aed0(Ctx &c);  // void bMulMatrix(bVector3 *dest, const bMatrix4 *m, const bVector3 *v)
void F_0025a890(Ctx &c);  // bAngle bATan(float x, float y)
void F_0025a5e0(Ctx &c);  // float bSin(float)
void F_0019cd90(Ctx &c);  // void RigidBody::ApplyForce(bVector3 *force, bVector3 *r)

namespace {

// void Mellovator::ResolveForces(), 0x21aed8: each wheel's ground force, from the slip of its contact patch turned into the wheel's
// heading, held to the grip; the suspension's force up; into the world, held again to what the tyre carries, raised by the boost,
// against the body's motion when the wheel is locked or the brake is on at a crawl; then put on the body at the wheel
void Mellovator_ResolveForces(Ctx &c)
{
    const u32 self = c.r[4].w[0], gp = c.r[28].w[0];
    const u32 sp = c.r[29].w[0] - 400;
    // the frame: force[4] at 0 (the wheel's), wheelpos_car at 64, the wheel in the world at 80, a vector at 96 (-CenterOfGravity, then
    // the contact's velocity, then the force in the world), temporaries at 112-148, pointers kept at 160-192
    SD(sp + 224, c.r[17].d[0]), SD(sp + 320, c.r[23].d[0]), SD(sp + 352, c.r[31].d[0]), SD(sp + 336, c.r[30].d[0]);
    SD(sp + 304, c.r[22].d[0]), SD(sp + 288, c.r[21].d[0]), SD(sp + 272, c.r[20].d[0]), SD(sp + 256, c.r[19].d[0]);
    SD(sp + 240, c.r[18].d[0]), SD(sp + 208, c.r[16].d[0]);
    SW(sp + 392, c.f[23].u), SW(sp + 384, c.f[22].u), SW(sp + 376, c.f[21].u), SW(sp + 368, c.f[20].u);
    SW(sp + 184, self + kMelloWheelSliding), SW(sp + 160, self + kMelloTouchingGround), SW(sp + 188, self + kMelloWW);
    SW(sp + 172, self + kMelloWheelForce + 4), SW(sp + 192, self + kMelloBrakeLocked), SW(sp + 168, self + kMelloWheelForce);
    SW(sp + 176, sp + 80), SW(sp + 164, sp + 64), SW(sp + 180, sp + 96);
    c.r[29].d[0] = sext(sp);
    c.r[17].d[0] = c.r[4].d[0];
    c.r[23].d[0] = sext(self + kMelloSuspensionForce);
    c.r[3].d[0] = sext(LW(self + kMelloBody));
    c.r[2].d[0] = sext(LW(self + kMelloCTI));
    c.r[5].d[0] = 3, c.r[4].d[0] = (u64)(s64)-1;
    for (;;) {  // bVector3's empty constructor, four times
        c.r[5].d[0] = sext(c.r[5].w[0] - 1);
        if (c.r[5].d[0] == c.r[4].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    c.r[20].d[0] = 0;  // i
    for (;;) {
        const u32 i = c.r[20].w[0];
        // the wheel in the world: bMulMatrix(sp + 80, &pBody->State.R, -CTI->CenterOfGravity + CTI->Wheels[i].Position)
        c.vf[1].q = LQ(c.r[2].w[0] + kCTICenterOfGravity);
        c.r[16].d[0] = sext(i << 5);
        vput(c, 1, 15, ee_sub4(vget(c, 0), vget(c, 1)));
        c.r[2].d[0] = sext(c.r[16].w[0] + c.r[2].w[0]);
        SQ(sp + 96, c.vf[1].q);
        c.r[5].d[0] = sext(c.r[3].w[0] + kBodyR);
        c.vf[2].q = LQ(c.r[2].w[0] + kCTIWheelPosition);
        c.vf[1].q = LQ(sp + 96);
        vput(c, 1, 15, ee_add4(vget(c, 1), vget(c, 2)));
        c.r[4].d[0] = sext(LW(sp + 176));
        SQ(sp + 64, c.vf[1].q);
        c.r[18].d[0] = sext(i << 2);
        c.r[6].d[0] = sext(LW(sp + 164));
        c.r[30].d[0] = c.r[18].d[0];
        c.r[31].d[0] = 0x21afe4;
        F_0025aed0(c);
        const u32 off4 = c.r[18].w[0];
        c.r[2].d[0] = sext(LW(sp + 184));
        c.r[4].d[0] = sext(LW(sp + 160));
        c.r[19].d[0] = sext(c.r[2].w[0] + off4);
        c.r[3].d[0] = sext(c.r[4].w[0] + off4);
        SW(c.r[19].w[0], 0);
        c.r[2].d[0] = sext(LW(c.r[3].w[0]));
        c.r[22].d[0] = (s64)c.r[20].d[0] < 2;  // a front wheel: steered
        if (c.r[2].d[0] != 0) {  // TouchingGround[i]
            // the contact's velocity in the world (sp + 96, 100): the body's and its spin about z across the wheel's place
            const u32 body = LW(self + kMelloBody);
            c.r[2].d[0] = sext(body);
            c.f[2].u = LW(sp + 84);
            c.r[3].d[0] = sext(body + kBodyAngularVelocity);
            c.f[1].u = LW(body + kBodyVelocity);
            c.f[0].u = LW(body + kBodyAngularVelocity + 8);
            c.f[3].u = LW(sp + 80);
            c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
            c.f[22].u = LW(gp - 27272);  // bAngle to radians
            c.f[1].f = ee_sub(c.f[1].f, c.f[0].f);
            SW(sp + 96, c.f[1].u);
            c.f[0].u = LW(body + kBodyAngularVelocity + 8);
            c.f[1].u = LW(body + kBodyVelocity + 4);
            c.f[0].f = ee_mul(c.f[0].f, c.f[3].f);
            c.f[1].f = ee_add(c.f[1].f, c.f[0].f);
            SW(sp + 100, c.f[1].u);
            // the wheel's heading in f20: the body's (bATan of its x axis), and the steering on a front wheel
            c.f[13].u = LW(body + kBodyR + 4);
            c.f[12].u = LW(body + kBodyR);
            c.r[31].d[0] = 0x21b04c;
            F_0025a890(c);  // bATan
            c.f[0].u = c.r[2].w[0];
            c.f[0].f = (float)(s32)c.f[0].u;
            c.f[20].f = ee_mul(c.f[0].f, c.f[22].f);
            if (c.r[22].d[0] != 0) {
                c.r[2].d[0] = LH(self + kMelloSteering);
                c.f[0].u = c.r[2].w[0];
                c.f[0].f = (float)(s32)c.f[0].u;
                c.f[0].f = ee_mul(c.f[0].f, c.f[22].f);
                c.f[20].f = ee_add(c.f[20].f, c.f[0].f);
            }
            c.f[23].u = LW(gp - 27268);  // pi / 2
            c.r[21].d[0] = sext(i << 3);
            c.f[12].f = ee_add(c.f[20].f, c.f[23].f);
            c.r[31].d[0] = 0x21b088;
            F_0025a5e0(c);  // cos = bSin(heading + pi / 2)
            c.f[21].u = c.f[0].u;
            c.f[12].u = c.f[20].u;
            c.r[31].d[0] = 0x21b094;
            F_0025a5e0(c);  // sin
            // the velocity in the wheel's frame (112; 116 = 132), less the tyre's own speed along it: the slip (128, 132), into
            // WheelSlip[i]
            c.f[1].u = LW(sp + 96);
            c.f[5].u = c.f[0].u;
            c.f[0].u = LW(sp + 100);
            c.f[2].u = c.f[1].u ^ 0x80000000u;
            c.r[3].d[0] = sext(LW(sp + 188));
            c.f[4].f = ee_mul(c.f[0].f, c.f[21].f);
            lui_mtc1(c, 6, 0x3f800000);
            c.f[0].f = ee_mul(c.f[0].f, c.f[5].f);
            c.r[2].d[0] = sext(c.r[3].w[0] + off4);
            c.f[1].f = ee_mul(c.f[1].f, c.f[21].f);
            c.f[3].u = LW(c.r[2].w[0]);  // State.ww[i]
            c.f[2].f = ee_mul(c.f[2].f, c.f[5].f);
            c.r[3].d[0] = sext(LW(self + kMelloCTI));
            c.r[2].d[0] = sext(c.r[21].w[0] + self);
            c.f[1].f = ee_add(c.f[1].f, c.f[0].f);
            c.r[3].d[0] = sext(c.r[3].w[0] + c.r[16].w[0]);
            c.f[2].f = ee_add(c.f[2].f, c.f[4].f);
            c.r[2].d[0] = sext(c.r[2].w[0] + kMelloWheelSlip);
            SW(sp + 112, c.f[1].u), SW(sp + 132, c.f[2].u), SW(sp + 116, c.f[2].u);
            c.f[0].u = LW(c.r[3].w[0] + kCTIWheelRadius);
            c.f[3].f = ee_mul(c.f[3].f, c.f[0].f);
            c.f[1].f = ee_sub(c.f[1].f, c.f[3].f);
            SW(sp + 128, c.f[1].u);
            SW(c.r[2].w[0], c.f[1].u);
            SW(c.r[2].w[0] + 4, c.f[2].u);
            // the slip's size in f5; the grip in f6: 1, a quarter of Grip past 0.05 of it; sliding past 6
            c.f[3].u = LW(sp + 128);
            c.f[2].u = LW(sp + 132);
            c.f[0].f = ee_mul(c.f[3].f, c.f[3].f);
            c.f[1].f = ee_mul(c.f[2].f, c.f[2].f);
            c.f[0].f = ee_add(c.f[0].f, c.f[1].f);
            c.f[5].f = ee_sqrt(c.f[0].f);
            c.f[1].u = LW(self + kMelloGrip);
            c.f[0].u = LW(gp - 27264);  // 0.05f
            lui_mtc1(c, 4, 0x3e800000);  // 0.25f
            c.f[0].f = ee_mul(c.f[1].f, c.f[0].f);
            c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[5].f);
            c.f[4].f = ee_mul(c.f[1].f, c.f[4].f);
            if (c.fcr31 & FCR31_C) c.f[6].u = c.f[4].u;
            lui_mtc1(c, 0, 0x40c00000);  // 6.0f
            c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[5].f);
            c.r[2].d[0] = 1;
            if (c.fcr31 & FCR31_C) SW(c.r[19].w[0], 1);
            // the wheel's force (144, 148): -slip * grip * SuspensionForce[i] * 1.25
            c.f[3].u ^= 0x80000000u;
            c.r[2].d[0] = sext(c.r[23].w[0] + off4);
            c.f[2].u ^= 0x80000000u;
            c.f[0].u = LW(c.r[2].w[0]);
            lui_mtc1(c, 1, 0x3fa00000);
            c.f[3].f = ee_mul(c.f[3].f, c.f[6].f);
            c.f[0].f = ee_mul(c.f[0].f, c.f[1].f);
            c.f[2].f = ee_mul(c.f[2].f, c.f[6].f);
            c.f[20].u = 0;
            c.f[3].f = ee_mul(c.f[3].f, c.f[0].f);
            c.f[2].f = ee_mul(c.f[2].f, c.f[0].f);
            SW(sp + 144, c.f[3].u);
            SW(sp + 148, c.f[2].u);
            // turned back by the steering alone, into the body's frame: force[i].x, y
            if (c.r[22].d[0] != 0) {
                c.r[2].d[0] = LH(self + kMelloSteering);
                c.f[0].u = c.r[2].w[0];
                c.f[0].f = (float)(s32)c.f[0].u;
                c.f[20].f = ee_mul(c.f[0].f, c.f[22].f);
            }
            c.f[12].f = ee_add(c.f[20].f, c.f[23].f);
            c.r[19].d[0] = sext(i << 4);
            c.r[31].d[0] = 0x21b1c0;
            F_0025a5e0(c);  // cos
            c.f[21].u = c.f[0].u;
            c.f[12].u = c.f[20].u;
            c.r[31].d[0] = 0x21b1cc;
            F_0025a5e0(c);  // sin
            c.f[5].u = c.f[0].u;
            c.f[2].u = LW(sp + 144);
            c.f[0].u = LW(sp + 148);
            c.r[2].d[0] = sext(sp + c.r[19].w[0]);
            c.f[2].f = ee_mul(c.f[21].f, c.f[2].f);
            c.f[0].f = ee_mul(c.f[5].f, c.f[0].f);
            c.f[2].f = ee_sub(c.f[2].f, c.f[0].f);
            SW(c.r[2].w[0], c.f[2].u);
            c.f[1].u = LW(sp + 144);
            c.f[0].u = LW(sp + 148);
            c.f[1].f = ee_mul(c.f[5].f, c.f[1].f);
            c.f[0].f = ee_mul(c.f[21].f, c.f[0].f);
            c.f[1].f = ee_add(c.f[1].f, c.f[0].f);
            SW(c.r[2].w[0] + 4, c.f[1].u);
        } else {
            c.r[19].d[0] = sext(i << 4);
            c.r[21].d[0] = sext(i << 3);
            c.r[2].d[0] = sext(sp + c.r[19].w[0]);
            SW(c.r[2].w[0] + 4, 0);
            SW(c.r[2].w[0], 0);
        }
        // force[i].z = SuspensionForce[i]; into the world: bMulMatrix(sp + 96, &pBody->State.R, &force[i])
        c.r[16].d[0] = sext(c.r[23].w[0] + off4);
        c.r[2].d[0] = sext(sp + c.r[19].w[0]);
        c.f[0].u = LW(c.r[16].w[0]);
        c.r[6].d[0] = c.r[2].d[0];
        c.r[5].d[0] = sext(LW(self + kMelloBody));
        SW(c.r[2].w[0] + 8, c.f[0].u);
        c.r[5].d[0] = sext(c.r[5].w[0] + kBodyR);
        c.r[4].d[0] = sext(LW(sp + 180));
        c.r[31].d[0] = 0x21b240;
        F_0025aed0(c);
        c.r[4].d[0] = sext(LW(sp + 160));
        c.r[2].d[0] = sext(c.r[4].w[0] + off4);
        c.r[3].d[0] = sext(LW(c.r[2].w[0]));
        c.f[5].u = LW(sp + 96);
        if (c.r[3].d[0] != 0) {
            // on the ground: x, y held to SuspensionForce * 1000 * Grip (f2 against the size f6), then raised by the boost
            c.f[4].u = LW(sp + 100);
            c.f[1].f = ee_mul(c.f[5].f, c.f[5].f);
            c.f[2].u = LW(c.r[16].w[0]);
            c.f[3].f = ee_mul(c.f[4].f, c.f[4].f);
            lui_mtc1(c, 0, 0x447a0000);  // 1000.0f
            c.f[2].f = ee_mul(c.f[2].f, c.f[0].f);
            c.f[1].f = ee_add(c.f[1].f, c.f[3].f);
            c.f[6].f = ee_sqrt(c.f[1].f);
            c.f[0].u = LW(self + kMelloGrip);
            c.f[2].f = ee_mul(c.f[2].f, c.f[0].f);
            c.fcr31 = fcl_lt(c.fcr31, c.f[2].f, c.f[6].f);
            if (c.fcr31 & FCR31_C) {
                c.f[0].f = ee_div(c.f[2].f, c.f[6].f);
                c.f[1].f = ee_mul(c.f[4].f, c.f[0].f);
                c.f[0].f = ee_mul(c.f[5].f, c.f[0].f);
                SW(sp + 100, c.f[1].u);
                c.f[4].u = c.f[1].u;
                SW(sp + 96, c.f[0].u);
                c.f[5].u = c.f[0].u;
            }
            c.f[1].u = LW(self + kMelloBoost);
            lui_mtc1(c, 3, 0x3f800000);
            c.f[0].u = 0;
            c.f[1].f = ee_sub(c.f[1].f, c.f[3].f);
            c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[1].f);
            if (c.fcr31 & FCR31_C) {
                lui_mtc1(c, 0, 0x40200000);  // 2.5f
                c.f[0].f = ee_mul(c.f[1].f, c.f[0].f);
                c.f[0].f = ee_add(c.f[0].f, c.f[3].f);
            } else
                c.f[0].u = c.f[3].u;
            c.f[3].f = ee_mul(c.f[4].f, c.f[0].f);
            c.r[3].d[0] = sext(LW(sp + 192));
            c.f[4].f = ee_mul(c.f[5].f, c.f[0].f);
            c.r[2].d[0] = sext(c.r[3].w[0] + off4);
            c.r[3].d[0] = sext(LW(c.r[2].w[0]));  // BrakeLocked[i]
            SW(sp + 100, c.f[3].u);
            SW(sp + 96, c.f[4].u);
            // a locked wheel, or the brake on at a crawl: the force against the body's own axes instead (against); otherwise held
            // again when past what the tyre carries (other)
            bool against = false, other = false;
            if (c.r[3].d[0] != 0) {
                c.r[3].d[0] = sext(LW(self + kMelloBody));
                c.r[3].d[0] = sext(c.r[3].w[0] + kBodyR);
                c.r[2].d[0] = sext(c.r[23].w[0] + c.r[30].w[0]);
                against = true;
            } else {
                c.f[1].u = LW(self + kMelloBrake);
                c.f[0].u = LW(gp - 27260);
                c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[1].f);
                if (c.fcr31 & FCR31_C) {
                    c.r[3].d[0] = sext(LW(self + kMelloBody));
                    c.vf[1].q = LQ(c.r[3].w[0] + kBodyVelocity);
                    vput(c, 1, 0xe, ee_mul4(vget(c, 1), vget(c, 1)));
                    vput(c, 2, 0x8, ee_add4(vget(c, 1), vf_splat(c.vf[1].f[1])));
                    vput(c, 2, 0x8, ee_add4(vget(c, 2), vf_splat(c.vf[1].f[2])));
                    c.r[4].q = c.vf[2].q;
                    c.f[0].u = c.r[4].w[0];
                    c.f[0].f = ee_sqrt(c.f[0].f);
                    c.f[1].u = LW(gp - 27256);
                    c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[1].f);
                    c.r[3].d[0] = sext(c.r[3].w[0] + kBodyR);
                    if (c.fcr31 & FCR31_C) {
                        c.r[2].d[0] = sext(c.r[23].w[0] + c.r[30].w[0]);
                        against = true;
                    } else
                        other = true;
                } else
                    other = true;
            }
            if (against) {
                const u32 r = c.r[3].w[0];  // &pBody->State.R
                c.f[0].u = LW(r + 40);
                c.f[2].u = LW(c.r[2].w[0]);
                c.f[1].u = LW(r + 32);
                c.f[2].f = ee_div(c.f[2].f, c.f[0].f);
                c.f[1].u ^= 0x80000000u;
                c.f[1].f = ee_mul(c.f[1].f, c.f[2].f);
                c.f[1].f = ee_add(c.f[4].f, c.f[1].f);
                SW(sp + 96, c.f[1].u);
                c.f[0].u = LW(r + 36);
                c.f[0].u ^= 0x80000000u;
                c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
                c.f[0].f = ee_add(c.f[3].f, c.f[0].f);
                SW(sp + 100, c.f[0].u);
            } else if (other) {
                c.fcr31 = fcl_lt(c.fcr31, c.f[6].f, c.f[2].f);
                c.r[2].d[0] = sext(c.r[23].w[0] + off4);
                if (c.fcr31 & FCR31_C) {
                    c.r[3].d[0] = sext(LW(self + kMelloBody));
                    c.f[3].u = LW(c.r[2].w[0]);
                    c.r[3].d[0] = sext(c.r[3].w[0] + kBodyR);
                    const u32 r = c.r[3].w[0];
                    c.f[0].u = LW(r + 40);
                    c.f[2].u = LW(r + 16);
                    c.f[3].f = ee_div(c.f[3].f, c.f[0].f);
                    c.f[2].f = std::fabs(c.f[2].f);
                    c.f[0].u = LW(r + 32);
                    c.f[1].u = LW(sp + 96);
                    c.f[0].u ^= 0x80000000u;
                    c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
                    c.f[0].f = ee_mul(c.f[0].f, c.f[3].f);
                    c.f[1].f = ee_add(c.f[1].f, c.f[0].f);
                    SW(sp + 96, c.f[1].u);
                    c.f[2].u = LW(r + 20);
                    c.f[2].f = std::fabs(c.f[2].f);
                    c.f[0].u = LW(r + 36);
                    c.f[1].u = LW(sp + 100);
                    c.f[0].u ^= 0x80000000u;
                    c.f[0].f = ee_mul(c.f[0].f, c.f[2].f);
                    c.f[0].f = ee_mul(c.f[0].f, c.f[3].f);
                    c.f[1].f = ee_add(c.f[1].f, c.f[0].f);
                    SW(sp + 100, c.f[1].u);
                }
            }
        }
        // pBody->ApplyForce(the force in the world, the wheel's place); WheelForce[i] = force[i].x, y
        c.r[4].d[0] = sext(LW(self + kMelloBody));
        c.r[20].d[0] = sext(c.r[20].w[0] + 1);
        c.r[5].d[0] = sext(LW(sp + 180));
        c.r[6].d[0] = sext(LW(sp + 176));
        c.r[31].d[0] = 0x21b428;
        F_0019cd90(c);
        c.r[3].d[0] = sext(LW(sp + 168));
        c.r[2].d[0] = sext(sp + c.r[19].w[0]);
        c.f[1].u = LW(c.r[2].w[0]);
        c.r[5].d[0] = sext(c.r[3].w[0] + c.r[21].w[0]);
        c.f[0].u = LW(c.r[2].w[0] + 4);
        c.r[3].d[0] = sext(LW(sp + 172));
        SW(c.r[5].w[0], c.f[1].u);
        c.r[4].d[0] = sext(c.r[3].w[0] + c.r[21].w[0]);
        c.r[3].d[0] = (s64)c.r[20].d[0] < 4;
        SW(c.r[4].w[0], c.f[0].u);
        if (!c.r[3].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
        c.r[2].d[0] = sext(LW(self + kMelloCTI));
        c.r[3].d[0] = sext(LW(self + kMelloBody));
    }
    c.r[31].d[0] = ld(sp + 352), c.r[30].d[0] = ld(sp + 336), c.r[23].d[0] = ld(sp + 320), c.r[22].d[0] = ld(sp + 304);
    c.r[21].d[0] = ld(sp + 288), c.r[20].d[0] = ld(sp + 272), c.r[19].d[0] = ld(sp + 256), c.r[18].d[0] = ld(sp + 240);
    c.r[17].d[0] = ld(sp + 224), c.r[16].d[0] = ld(sp + 208);
    c.f[23].u = LW(sp + 392), c.f[22].u = LW(sp + 384), c.f[21].u = LW(sp + 376), c.f[20].u = LW(sp + 368);
    c.r[29].d[0] = sext(sp + 400);
}

// ---- TopologyCoordinate: the track's height under a point ----

const u32 kTCInterestBBoxMax = 8, kTCTrackPolygonTable = 32, kTCNumTrackPolygons = 676, kTCPreviousTrackPolygon = 688;
const u32 kPolyNumVertices = 9, kPolyFlags = 10, kPolyTerrainType = 11, kPolyBBoxMin = 20, kPolyBBoxMax = 28, kPolyVertices = 48,
          kPolyNormal = 112, kPolyPlaneDistance = 124;  // TrackPolygon; its vertices are bVector3s, 16 bytes each
const u32 kMinusFltMax = 0x330324, kFltMax = 0x330328;     // -FLT_MAX and FLT_MAX, read from the rodata as the retail code does

void fsub(Ctx &c, int d, int s, int t) { c.f[d].f = ee_sub(c.f[s].f, c.f[t].f); }
void fmul(Ctx &c, int d, int s, int t) { c.f[d].f = ee_mul(c.f[s].f, c.f[t].f); }

// one edge of TrackPolygon::GetAmountOutside, a to b (their x and y in the FPRs ax, ay, bx, by), the point in px, py:
//   amount_outside (f6) = amount_outside >? (b.y - a.y) * (p.x - a.x) - (b.x - a.x) * (p.y - a.y)
// the differences go into rby, rpx, rbx, rpy and the products over the first and the third, as the retail function allocates them
void edge_outside(Ctx &c, int ax, int ay, int bx, int by, int px, int py, int rby, int rpx, int rbx, int rpy)
{
    fsub(c, rby, by, ay), fsub(c, rpx, px, ax), fsub(c, rbx, bx, ax), fsub(c, rpy, py, ay);
    fmul(c, rby, rby, rpx), fmul(c, rbx, rbx, rpy);
    fsub(c, rby, rby, rbx);
    c.f[6].f = EE_GT(c.f[6].f, c.f[rby].f) ? c.f[6].f : c.f[rby].f;  // MAX.S
}

// TrackPolygon::GetElevation: (PlaneDistance - (Normal[0] * x + Normal[1] * y)) / Normal[2], x and y in the FPRs px, py, into d
void plane_elevation(Ctx &c, u32 polygon, int px, int py, int d)
{
    c.f[0].u = LW(polygon + kPolyNormal), c.f[1].u = LW(polygon + kPolyNormal + 4);
    fmul(c, 0, 0, px);
    c.f[2].u = LW(polygon + kPolyPlaneDistance);
    fmul(c, 1, 1, py);
    c.f[3].u = LW(polygon + kPolyNormal + 8);
    c.f[0].f = ee_add(c.f[0].f, c.f[1].f);
    fsub(c, 2, 2, 0);
    c.f[d].f = ee_div(c.f[2].f, c.f[3].f);
}
}  // namespace

void F_002594e0(Ctx &c);  // int bBoundingBoxIsInside(bVector2 *bbox_min, bVector2 *bbox_max, bVector2 *point, float extra_width)
void F_00151d30(Ctx &c);  // void TopologyCoordinate::SetInterestBBox(bVector2 *position, float radius, bVector2 *velocity)

namespace {

// float TopologyCoordinate::GetElevation(const bVector3 *position, TerrainType *type, bVector3 *normal, bool *point_valid), 0x152070:
// the track's height under a point, with its terrain and normal: the polygon the point was over last time if it still is, else the
// highest polygon of the interest box under the point (below a metre over it first, then at any height), moved to the table's front
//   if (point_valid) *point_valid = true;
//   if (pPreviousTrackPolygon && pPreviousTrackPolygon->GetAmountOutside(position) < 0.0f) { its elevation, type, normal; return }
//   if (!bBoundingBoxIsInside(&InterestBBoxMin, &InterestBBoxMax, position, 0.0f)) SetInterestBBox(position, 8.0f, 0);
//   float max_elevation = position->z + 1.0f; int found = -1;
//   for (int pass = 0; pass < 2; pass++) {
//       float highest = -FLT_MAX; int highest_n = -1;
//       for (int n = 0; n < NumTrackPolygons; n++) {
//           TrackPolygon *polygon = TrackPolygonTable[n];
//           if (the point is outside its bbox) continue;
//           float amount = polygon->GetAmountOutside(position);
//           if (amount <= 0.0f) {
//               elevation = polygon->GetElevation(position);
//               if (highest < elevation && elevation < max_elevation) {
//                   highest = elevation;
//                   if (!polygon->IsInfinitelyHigh() && amount < 0.0f) { pPreviousTrackPolygon = polygon; found = n; goto found; }
//                   highest_n = n;
//               }
//           }
//       }
//       if (highest_n >= 0) { found = highest_n; elevation = highest; goto found; }
//       max_elevation = FLT_MAX;
//   }
//   if (point_valid) *point_valid = false;
//   elevation = position->z;
// found:
//   if (found >= 0) { polygon = TrackPolygonTable[found]; if (found >= 5) { table[1..found] = table[0..found-1]; table[0] = polygon; }
//                     if (type) *type = its terrain; if (normal) *normal = its normal; }
//   else { if (type) *type = TERRAIN_TYPE_ROAD; if (normal) normal->x = 0, normal->y = 0, normal->z = -1; }
//   return elevation;
void TopologyCoordinate_GetElevation(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 96;
    SD(sp + 64, c.r[20].d[0]), SD(sp + 48, c.r[19].d[0]), SD(sp + 32, c.r[18].d[0]), SD(sp + 16, c.r[17].d[0]);
    SD(sp + 0, c.r[16].d[0]), SD(sp + 80, c.r[31].d[0]);
    c.r[29].d[0] = sext(sp);
    c.r[20].d[0] = c.r[8].d[0];  // s4 = point_valid
    c.r[19].d[0] = c.r[6].d[0];  // s3 = type
    c.r[18].d[0] = c.r[7].d[0];  // s2 = normal
    c.r[17].d[0] = c.r[4].d[0];  // s1 = this
    c.r[16].d[0] = c.r[5].d[0];  // s0 = position
    const u32 self = c.r[17].w[0], pos = c.r[16].w[0];
    auto leave = [&] {
        c.r[31].d[0] = ld(sp + 80), c.r[20].d[0] = ld(sp + 64), c.r[19].d[0] = ld(sp + 48), c.r[18].d[0] = ld(sp + 32);
        c.r[17].d[0] = ld(sp + 16), c.r[16].d[0] = ld(sp + 0);
        c.r[29].d[0] = sext(sp + 96);
    };
    if (c.r[20].d[0]) {
        c.r[2].d[0] = 1;
        SW(c.r[20].w[0], 1);
    }

    // the polygon the point was over last time: the point's x in f12 (and f14, the plane's copy), its y in f11
    const u32 prev = LW(self + kTCPreviousTrackPolygon);
    c.r[4].d[0] = sext(prev);
    c.r[5].d[0] = c.r[4].d[0];
    if (prev) {
        c.f[10].u = LW(prev + kPolyVertices + 4);
        c.f[12].u = LW(pos);
        c.f[9].u = LW(prev + kPolyVertices);
        c.f[5].u = LW(prev + kPolyVertices + 20);
        c.f[14].u = c.f[12].u;
        c.f[4].u = LW(prev + kPolyVertices + 16);
        c.f[11].u = LW(pos + 4);
        lui_mtc1(c, 6, 0xbf800000);  // amount_outside = -1.0f
        c.f[13].u = 0;
        edge_outside(c, 9, 10, 4, 5, 12, 11, 0, 3, 1, 2);  // [0] -> [1]
        c.fcr31 = fcl_lt(c.fcr31, c.f[13].f, c.f[6].f);
        if (!(c.fcr31 & FCR31_C)) {
            c.f[8].u = LW(prev + kPolyVertices + 36);
            c.f[7].u = LW(prev + kPolyVertices + 32);
            edge_outside(c, 4, 5, 7, 8, 12, 11, 1, 2, 0, 3);  // [1] -> [2]
            c.fcr31 = fcl_lt(c.fcr31, c.f[13].f, c.f[6].f);
            if (!(c.fcr31 & FCR31_C)) {
                c.f[5].u = LW(prev + kPolyVertices + 52);
                c.f[4].u = LW(prev + kPolyVertices + 48);
                edge_outside(c, 4, 5, 9, 10, 12, 11, 0, 2, 1, 3);  // [3] -> [0]
                c.fcr31 = fcl_lt(c.fcr31, c.f[13].f, c.f[6].f);
                c.r[2].d[0] = 4;
                if (!(c.fcr31 & FCR31_C)) {
                    c.r[3].d[0] = (u64)(s64)(s8)LB(prev + kPolyNumVertices);
                    if (c.r[3].d[0] == c.r[2].d[0]) edge_outside(c, 7, 8, 4, 5, 12, 11, 0, 2, 1, 3);  // [2] -> [3]
                }
            }
        }
        c.f[0].u = 0;
        c.fcr31 = fcl_lt(c.fcr31, c.f[6].f, c.f[0].f);
        if (c.fcr31 & FCR31_C) {  // still inside it
            plane_elevation(c, prev, 14, 11, 0);
            if (c.r[19].d[0]) {
                c.r[2].d[0] = (u64)(s64)(s8)LB(prev + kPolyTerrainType);
                SW(c.r[19].w[0], c.r[2].w[0]);
            }
            if (c.r[18].d[0]) {
                c.vf[1].q = LQ(prev + kPolyNormal);
                SQ(c.r[18].w[0], c.vf[1].q);
            }
            leave();
            return;
        }
    }

    // the interest box round the point, made again if the point has left it
    c.f[12].u = 0;
    c.r[4].d[0] = c.r[17].d[0], c.r[5].d[0] = sext(self + kTCInterestBBoxMax), c.r[6].d[0] = c.r[16].d[0], c.r[31].d[0] = 0x152234;
    F_002594e0(c);  // bBoundingBoxIsInside(&InterestBBoxMin, &InterestBBoxMax, position, 0.0f)
    if (c.r[2].d[0] == 0) {
        lui_mtc1(c, 12, 0x41000000);  // 8.0f
        c.r[4].d[0] = c.r[17].d[0], c.r[5].d[0] = c.r[16].d[0], c.r[6].d[0] = 0, c.r[31].d[0] = 0x152254;
        F_00151d30(c);  // SetInterestBBox(position, 8.0f, 0)
    }
    c.f[16].u = LW(pos + 8);  // position->z
    c.r[9].d[0] = sext(self + kTCTrackPolygonTable);
    lui_mtc1(c, 0, 0x3f800000);
    c.r[7].d[0] = sext(0xffffffff);  // found = -1
    c.r[8].d[0] = sext(LW(self + kTCNumTrackPolygons));
    c.r[10].d[0] = 0;  // pass
    c.f[15].f = ee_add(c.f[16].f, c.f[0].f);  // max_elevation = position->z + 1.0f
    c.r[14].d[0] = 0x330000;
    c.r[12].d[0] = c.r[8].d[0];
    c.r[11].d[0] = 4;
    c.r[13].d[0] = 0x330000;
    for (;;) {
        c.f[14].u = LW(kMinusFltMax);    // highest = -FLT_MAX
        c.r[6].d[0] = sext(0xffffffff);  // highest_n = -1
        c.r[5].d[0] = 0;                 // n
        if ((s64)c.r[12].d[0] > 0) {
            c.f[12].u = LW(pos);  // the point's x; its y goes into f7
            c.r[2].d[0] = 0;
            for (;;) {
                c.r[2].d[0] = sext(c.r[2].w[0] + c.r[9].w[0]);
                const u32 polygon = LW(c.r[2].w[0]);
                c.r[3].d[0] = sext(polygon);
                c.f[0].u = LW(polygon + kPolyBBoxMin);
                c.fcr31 = fcl_le(c.fcr31, c.f[0].f, c.f[12].f);
                c.r[4].d[0] = sext(polygon + kPolyBBoxMin);
                if (!(c.fcr31 & FCR31_C)) goto next;
                c.f[0].u = LW(polygon + kPolyBBoxMax);
                c.fcr31 = fcl_le(c.fcr31, c.f[12].f, c.f[0].f);
                c.r[2].d[0] = sext(polygon + kPolyBBoxMax);
                if (!(c.fcr31 & FCR31_C)) goto next;
                c.f[0].u = LW(c.r[4].w[0] + 4);
                c.f[7].u = LW(pos + 4);
                c.fcr31 = fcl_le(c.fcr31, c.f[0].f, c.f[7].f);
                if (!(c.fcr31 & FCR31_C)) goto next;
                c.f[0].u = LW(c.r[2].w[0] + 4);
                c.fcr31 = fcl_le(c.fcr31, c.f[7].f, c.f[0].f);
                if (!(c.fcr31 & FCR31_C)) goto next;

                // amount_outside = polygon->GetAmountOutside(position)
                c.f[10].u = LW(polygon + kPolyVertices + 4);
                c.f[11].u = LW(polygon + kPolyVertices);
                c.f[5].u = LW(polygon + kPolyVertices + 20);
                c.f[4].u = LW(polygon + kPolyVertices + 16);
                lui_mtc1(c, 6, 0xbf800000);
                c.f[13].u = 0;
                edge_outside(c, 11, 10, 4, 5, 12, 7, 0, 2, 1, 3);  // [0] -> [1]
                c.fcr31 = fcl_lt(c.fcr31, c.f[13].f, c.f[6].f);
                if (!(c.fcr31 & FCR31_C)) {
                    c.f[9].u = LW(polygon + kPolyVertices + 36);
                    c.f[8].u = LW(polygon + kPolyVertices + 32);
                    edge_outside(c, 4, 5, 8, 9, 12, 7, 0, 2, 1, 3);  // [1] -> [2]
                    c.fcr31 = fcl_lt(c.fcr31, c.f[13].f, c.f[6].f);
                    if (!(c.fcr31 & FCR31_C)) {
                        c.f[5].u = LW(polygon + kPolyVertices + 52);
                        c.f[4].u = LW(polygon + kPolyVertices + 48);
                        edge_outside(c, 4, 5, 11, 10, 12, 7, 0, 2, 1, 3);  // [3] -> [0]
                        c.fcr31 = fcl_lt(c.fcr31, c.f[13].f, c.f[6].f);
                        if (!(c.fcr31 & FCR31_C)) {
                            c.r[2].d[0] = (u64)(s64)(s8)LB(polygon + kPolyNumVertices);
                            if (c.r[2].d[0] == c.r[11].d[0]) edge_outside(c, 8, 9, 4, 5, 12, 7, 0, 3, 1, 2);  // [2] -> [3]
                        }
                    }
                }
                c.f[4].u = 0;
                c.fcr31 = fcl_le(c.fcr31, c.f[6].f, c.f[4].f);
                if (!(c.fcr31 & FCR31_C)) goto next;

                // elevation (f2) = polygon->GetElevation(position): the highest so far under max_elevation?
                plane_elevation(c, polygon, 12, 7, 2);
                c.fcr31 = fcl_lt(c.fcr31, c.f[14].f, c.f[2].f);
                if (!(c.fcr31 & FCR31_C)) goto next;
                c.fcr31 = fcl_lt(c.fcr31, c.f[2].f, c.f[15].f);
                if (!(c.fcr31 & FCR31_C)) goto next;
                c.r[2].d[0] = (u64)LB(polygon + kPolyFlags) & 1;  // IsInfinitelyHigh()
                c.f[14].u = c.f[2].u;                             // highest = elevation
                if (c.r[2].d[0] == 0) {
                    c.fcr31 = fcl_lt(c.fcr31, c.f[6].f, c.f[4].f);
                    if (c.fcr31 & FCR31_C) {  // inside it, not on its edge: the one
                        SW(self + kTCPreviousTrackPolygon, polygon);
                        if (g_irq_pending) ps2_take_interrupts(c);
                        c.r[7].d[0] = c.r[5].d[0];  // found = n
                        goto found;
                    }
                }
                c.r[6].d[0] = c.r[5].d[0];  // highest_n = n
            next:
                c.r[5].d[0] = sext(c.r[5].w[0] + 1);
                const bool more = (s64)c.r[5].d[0] < (s64)c.r[8].d[0];
                c.r[2].d[0] = sext(c.r[5].w[0] << 2);
                if (!more) break;
                if (g_irq_pending) ps2_take_interrupts(c);
            }
        }
        c.r[10].d[0] = sext(c.r[10].w[0] + 1);
        if ((s64)c.r[6].d[0] >= 0) {  // found = highest_n, elevation = highest
            if (g_irq_pending) ps2_take_interrupts(c);
            c.r[7].d[0] = c.r[6].d[0];
            c.f[2].u = c.f[14].u;
            goto found;
        }
        c.r[2].d[0] = (s64)c.r[10].d[0] < 2;
        c.f[15].u = LW(kFltMax);  // max_elevation = FLT_MAX
        if (!c.r[2].d[0]) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    c.f[2].u = c.f[16].u;  // elevation = position->z
    if (c.r[20].d[0]) SW(c.r[20].w[0], 0);

found:
    c.r[2].d[0] = sext(c.r[7].w[0] << 2);
    if ((s64)c.r[7].d[0] >= 0) {
        c.r[3].d[0] = (s64)c.r[7].d[0] < 5;
        c.r[2].d[0] = sext(c.r[2].w[0] + c.r[9].w[0]);
        const u32 polygon = LW(c.r[2].w[0]);
        c.r[5].d[0] = sext(polygon);
        if (!c.r[3].d[0]) {  // found far down the table: it goes to the front, the ones before it one down
            c.r[3].d[0] = c.r[7].d[0];
            if ((s64)c.r[3].d[0] > 0) {
                c.r[4].d[0] = c.r[2].d[0];
                for (;;) {
                    c.r[2].d[0] = sext(LW(c.r[4].w[0] - 4));
                    c.r[3].d[0] = sext(c.r[3].w[0] - 1);
                    SW(c.r[4].w[0], c.r[2].w[0]);
                    c.r[4].d[0] = sext(c.r[4].w[0] - 4);
                    if ((s64)c.r[3].d[0] <= 0) break;
                    if (g_irq_pending) ps2_take_interrupts(c);
                }
            }
            SW(c.r[9].w[0], polygon);
        }
        if (c.r[19].d[0]) {
            c.r[2].d[0] = (u64)(s64)(s8)LB(polygon + kPolyTerrainType);
            SW(c.r[19].w[0], c.r[2].w[0]);
        }
        c.f[0].u = c.f[2].u;
        if (c.r[18].d[0]) {
            c.vf[1].q = LQ(polygon + kPolyNormal);
            SQ(c.r[18].w[0], c.vf[1].q);
        }
    } else {  // nothing under the point: the road, its normal straight down
        c.r[2].d[0] = 1;
        if (c.r[19].d[0]) SW(c.r[19].w[0], 1);
        c.f[0].u = c.f[2].u;
        if (c.r[18].d[0]) {
            lui_mtc1(c, 0, 0xbf800000);
            SW(c.r[18].w[0], 0), SW(c.r[18].w[0] + 8, c.f[0].u), SW(c.r[18].w[0] + 4, 0);
            c.f[0].u = c.f[2].u;
        }
    }
    leave();
}

}  // namespace

void F_0025af20(Ctx &c);  // void bTransposeMatrix(bMatrix4 *dest, const bMatrix4 *m)
void F_0019d368(Ctx &c);  // void bMulMatrixVector(bVector3 *dest, bMatrix4 *m, bVector3 *v)
void F_001a4818(Ctx &c);  // float Wheel::GetPilotFactor()
void F_001a4778(Ctx &c);  // void Wheel::CheckForBrakeLock(float)
void F_001a4d28(Ctx &c);  // float Wheel::GetLateralForce(float load, float slip_angle)
void F_0018b948(Ctx &c);  // void DriveTrain::GuessClutchTorque()
void F_001a4930(Ctx &c);  // void Wheel::GuessGroundForce(bVector2 *gf, int wascollision) (hooked: the native one below)
void F_001a5428(Ctx &c);  // void Wheel::GetHorizontalGroundForceInCarFrame(bVector3 *)
void F_001a4e88(Ctx &c);  // void Wheel::ModifyGroundForce(bVector2 *acc) (hooked)
void F_0018baa0(Ctx &c);  // void DriveTrain::ModifyClutchTorque()
void F_001a4ee0(Ctx &c);  // void Wheel::FinalizeGroundForce(int)
void F_0018bc10(Ctx &c);  // void DriveTrain::FinalizeClutchTorque()

namespace {

// ---- Wheel: the ground's force on the tyre, first guess ----

const u32 kWheelTI = 16, kWheelCI = 20, kWheelCS = 24, kWheelStateW = 32, kWheelWorldMatrix = 112, kWheelVelocity = 240,
          kWheelSlip = 256, kWheelBrakeLocked = 268, kWheelTerrain = 336, kWheelSlipping = 340, kWheelZForce = 344,
          kWheelCurrentSlip = 352, kWheelOldSlip = 356, kWheelBrake = 368, kWheelEBrake = 372, kWheelTractionBoost = 376,
          kWheelCatchupFriction = 380;
const u32 kTireInfoFriction = 16, kControlInfoBrake = 4, kControlInfoEBrake = 8, kCarStateDifficulty = 896, kCarStatePilot = 924;
const u32 kTerrainTable = 0x318c00, kTerrainSize = 144, kTerrainFriction = 36;  // the terrain types' table, read by $gp's neighbour

void fneg(Ctx &c, int d, int s) { c.f[d].u = c.f[s].u ^ 0x80000000u; }
void fdiv(Ctx &c, int d, int s, int t) { c.f[d].f = ee_div(c.f[s].f, c.f[t].f); }
void fadd(Ctx &c, int d, int s, int t) { c.f[d].f = ee_add(c.f[s].f, c.f[t].f); }
bool fc(const Ctx &c) { return (c.fcr31 & FCR31_C) != 0; }

// void Wheel::GuessGroundForce(bVector2 *gf, int wascollision), 0x1a4930: the brakes' torques against the spin (unless the wheel is
// locked), the contact's velocity in the wheel's frame (its slip angle, turned round going backwards, and the slip along the wheel), the
// grip the tyre, the terrain and the load give; a wheel that slides takes the force against its slip held to the grip, one that rolls
// the force of its torque along it and GetLateralForce across it
//   float bt = BrakeScale * Brake * CI->Brake, ebt = EBrakeScale * EBrake * CI->EBrake;
//   if (!BrakeLocked) AppliedTorque += State.w > 0 ? -bt : bt;  (the same for ebt)
//   bMatrix4 mat; bTransposeMatrix(&mat, &WorldMatrix); mat.v0.w = mat.v1.w = mat.v2.w = 0; bMulMatrixVector(&vel, &mat, &Velocity);
//   float slip_angle = bATan(vel.x, vel.y) * (2 pi / 65536), into -pi..pi; going backwards turned round by pi
//   CurrentSlip = OldSlip = State.w * WI->Radius - vel.x;
//   if (slip < -limit && AppliedTorque < 0 && ebt == 0 && !wascollision) AppliedTorque *= TorqueDamp;
//   float denom = |(slip, vel.y)|; bool is_slipping = false;
//   if (denom != 0 && (vel.y != 0 || vel.x != 0)) {
//       float groundfriction = TI->Friction * CatchupFrictionMultiplier * TractionBoost * the terrain's friction (* GetPilotFactor());
//       float dynamicfriction = ZForceScale * ZForce * groundfriction / denom;
//       CheckForBrakeLock(|vel.x| * ZForceScale * ZForce * groundfriction / |vel|);
//       is_slipping = |slip| > limit || |slip_angle| > TI->SlipAngle || BrakeLocked;
//   }
//   if (is_slipping) { Slipping = 1; GroundForce = -dynamicfriction * (slip, vel.y) (scaled down to groundfriction at the easy
//                      settings); Slip = (slip, vel.y) }
//   else { Slipping = 0; GroundForce.x = AppliedTorque / WI->Radius;
//          GroundForce.y = (vel.x > 0 ? 1 : -1) * +-GetLateralForce(ZForceScale * ZForce, |slip_angle|); Slip = 0 }
void Wheel_GuessGroundForce(Ctx &c)
{
    const u32 gp = c.r[28].w[0];
    const u32 sp = c.r[29].w[0] - 192;  // the frame: vel at 0, mat at 16
    c.r[29].d[0] = sext(sp);
    c.f[3].u = LW(gp - 19504);
    SD(sp + 112, c.r[18].d[0]), SD(sp + 96, c.r[17].d[0]);
    c.r[18].d[0] = c.r[6].d[0];  // s2 = wascollision
    SW(sp + 160, c.f[22].u);
    c.r[17].d[0] = c.r[4].d[0];  // s1 = this
    SW(sp + 152, c.f[21].u), SD(sp + 128, c.r[31].d[0]), SD(sp + 80, c.r[16].d[0]);
    SW(sp + 176, c.f[24].u), SW(sp + 168, c.f[23].u), SW(sp + 144, c.f[20].u);
    const u32 self = c.r[17].w[0];

    // the brakes' torques, bt in f3 and ebt in f22, each against the spin
    c.f[0].u = LW(gp - 19500);
    c.f[1].u = LW(self + kWheelBrake);
    c.f[2].u = LW(self + kWheelEBrake);
    c.r[2].d[0] = sext(LW(self + kWheelCI));
    fmul(c, 3, 3, 1);
    c.f[4].u = LW(self + kWheelStateW);
    fmul(c, 0, 0, 2);
    c.f[21].u = 0;
    c.f[1].u = LW(c.r[2].w[0] + kControlInfoEBrake);
    c.f[2].u = LW(c.r[2].w[0] + kControlInfoBrake);
    c.fcr31 = fcl_lt(c.fcr31, c.f[21].f, c.f[4].f);
    fmul(c, 22, 0, 1);
    fmul(c, 3, 3, 2);
    if (fc(c)) fneg(c, 3, 3);
    c.r[2].d[0] = sext(LW(self + kWheelBrakeLocked));
    if (c.r[2].d[0] == 0) {
        c.f[0].u = LW(self + kWheelAppliedTorque);
        fadd(c, 0, 0, 3);
        SW(self + kWheelAppliedTorque, c.f[0].u);
    }
    c.fcr31 = fcl_lt(c.fcr31, c.f[21].f, c.f[4].f);
    c.f[1].u = c.f[22].u;
    if (fc(c)) fneg(c, 1, 22);
    c.r[16].d[0] = sext(sp + 16);
    if (c.r[2].d[0] == 0) {
        c.f[0].u = LW(self + kWheelAppliedTorque);
        fadd(c, 0, 0, 1);
        SW(self + kWheelAppliedTorque, c.f[0].u);
    }

    // the contact's velocity in the wheel's frame: bTransposeMatrix(&mat, &WorldMatrix), its w lanes 0, bMulMatrixVector(&vel, ...)
    c.r[5].d[0] = sext(self + kWheelWorldMatrix);
    c.r[4].d[0] = c.r[16].d[0];
    c.r[31].d[0] = 0x1a49ec;
    F_0025af20(c);
    c.r[6].d[0] = sext(c.r[17].w[0] + kWheelVelocity);
    c.r[5].d[0] = c.r[16].d[0];
    SW(sp + 28, c.f[21].u);
    c.r[4].d[0] = c.r[29].d[0];
    SW(sp + 44, c.f[21].u), SW(sp + 60, c.f[21].u);
    c.r[31].d[0] = 0x1a4a08;
    F_0019d368(c);

    // slip_angle (f20) = bATan(vel.x, vel.y) in radians, into -pi..pi; turned round by pi going backwards
    c.f[12].u = LW(sp + 0), c.f[13].u = LW(sp + 4);
    c.r[31].d[0] = 0x1a4a14;
    F_0025a890(c);
    c.f[1].u = c.r[2].w[0];
    c.f[1].f = (float)(s32)c.f[1].u;
    c.f[0].u = LW(gp - 29328), c.f[2].u = LW(gp - 29324);  // 2 pi / 65536, pi
    fmul(c, 20, 1, 0);
    c.fcr31 = fcl_lt(c.fcr31, c.f[2].f, c.f[20].f);
    c.f[5].u = LW(sp + 0);
    if (fc(c)) {
        c.f[0].u = LW(gp - 29320);
        fsub(c, 20, 20, 0);
    }
    c.fcr31 = fcl_lt(c.fcr31, c.f[5].f, c.f[21].f);
    c.f[3].u = c.f[5].u;
    if (fc(c)) {
        fadd(c, 20, 20, 2);
        c.fcr31 = fcl_lt(c.fcr31, c.f[2].f, c.f[20].f);
        if (fc(c)) {
            c.f[0].u = LW(gp - 29316);
            fsub(c, 20, 20, 0);
        }
    }

    // slip = State.w * WI->Radius - vel.x, into CurrentSlip and OldSlip; braking hard against a spin the other way damps the torque
    c.r[2].d[0] = sext(LW(self + kWheelWI));
    c.f[0].u = LW(self + kWheelStateW);
    c.f[2].u = LW(c.r[2].w[0] + kWheelInfoRadius);
    c.f[1].u = LW(gp - 19508);
    fmul(c, 0, 0, 2);
    fneg(c, 1, 1);
    fsub(c, 0, 0, 3);
    c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[1].f);
    SW(self + kWheelCurrentSlip, c.f[0].u), SW(self + kWheelOldSlip, c.f[0].u);
    if (fc(c)) {
        c.f[1].u = LW(self + kWheelAppliedTorque);
        c.f[0].u = 0;
        c.fcr31 = fcl_lt(c.fcr31, c.f[1].f, c.f[0].f);
        if (fc(c)) {
            c.fcr31 = fcl_eq(c.fcr31, c.f[22].f, c.f[0].f);
            if (fc(c) && c.r[18].d[0] == 0) {
                c.f[0].u = LW(gp - 29312);
                fmul(c, 0, 1, 0);
                SW(self + kWheelAppliedTorque, c.f[0].u);
            }
        }
    }
    c.f[23].u = LW(self + kWheelCurrentSlip);  // slip

    // denom (f24) = |(slip, vel.y)|; is_slipping (s0)
    c.r[16].d[0] = 0;
    c.f[4].u = LW(sp + 4);
    fmul(c, 0, 23, 23);
    c.r[1].d[0] = 0x3f800000, c.f[22].u = 0x3f800000;
    fmul(c, 1, 4, 4);
    c.f[21].u = 0;
    fadd(c, 0, 0, 1);
    c.f[24].f = ee_sqrt(c.f[0].f);
    c.fcr31 = fcl_eq(c.fcr31, c.f[24].f, c.f[21].f);
    bool moving = !fc(c);
    if (moving) {
        c.fcr31 = fcl_eq(c.fcr31, c.f[4].f, c.f[21].f);
        if (fc(c)) {
            c.fcr31 = fcl_eq(c.fcr31, c.f[3].f, c.f[21].f);
            moving = !fc(c);
        }
    }
    if (moving) {
        // groundfriction (f22) = TI->Friction * CatchupFrictionMultiplier * (TractionBoost * the terrain's friction), by the pilot
        c.r[2].d[0] = sext(LW(self + kWheelTerrain));
        c.r[4].d[0] = kTerrainSize;
        c.r[3].d[0] = 0x320000;
        c.r[5].d[0] = sext(LW(self + kWheelTI));
        c.r[2].d[0] = opl_mult(c, c.r[2].w[0], c.r[4].w[0], 0);
        c.r[3].d[0] = sext(c.r[3].w[0] - 29696);
        c.f[2].u = LW(c.r[5].w[0] + kTireInfoFriction);
        c.r[4].d[0] = 1;
        c.f[3].u = LW(self + kWheelCatchupFriction);
        c.f[0].u = LW(self + kWheelTractionBoost);
        c.r[2].d[0] = sext(c.r[2].w[0] + c.r[3].w[0]);
        fmul(c, 2, 2, 3);
        c.f[1].u = LW(c.r[2].w[0] + kTerrainFriction);
        c.r[3].d[0] = sext(LW(self + kWheelCS));
        fmul(c, 0, 0, 1);
        c.r[2].d[0] = sext(LW(c.r[3].w[0] + kCarStatePilot));
        fmul(c, 22, 2, 0);
        if (c.r[2].d[0] == c.r[4].d[0]) {
            c.r[4].d[0] = c.r[17].d[0];
            c.r[31].d[0] = 0x1a4b84;
            F_001a4818(c);  // GetPilotFactor()
            fmul(c, 22, 22, 0);
            c.f[5].u = LW(sp + 0);
            c.f[4].u = LW(sp + 4);
        }
        // dynamicfriction (f21) = ZForceScale * ZForce * groundfriction / denom; CheckForBrakeLock(|vel.x| * that / |vel|)
        c.f[12].u = LW(gp - 19488);
        fmul(c, 2, 4, 4);
        c.f[1].u = LW(self + kWheelZForce);
        fmul(c, 0, 5, 5);
        fmul(c, 12, 12, 1);
        fadd(c, 0, 0, 2);
        fmul(c, 12, 12, 22);
        fdiv(c, 21, 12, 24);
        c.f[0].f = ee_sqrt(c.f[0].f);
        fdiv(c, 12, 12, 0);
        c.f[1].f = std::fabs(c.f[5].f);
        c.r[4].d[0] = c.r[17].d[0];
        fmul(c, 12, 1, 12);
        c.r[31].d[0] = 0x1a4bc8;
        F_001a4778(c);
        // slipping: past the slip limit, past the tyre's slip angle, or locked
        c.f[1].f = std::fabs(c.f[23].f);
        c.f[0].u = LW(gp - 19508);
        c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[1].f);
        if (fc(c)) {
            c.r[16].d[0] = 1;
        } else {
            c.f[0].f = std::fabs(c.f[20].f);
            c.r[2].d[0] = sext(LW(self + kWheelTI));
            c.f[1].u = LW(c.r[2].w[0] + 0);
            c.fcr31 = fcl_lt(c.fcr31, c.f[1].f, c.f[0].f);
            if (fc(c)) {
                c.r[16].d[0] = 1;
            } else {
                c.r[2].d[0] = sext(LW(self + kWheelBrakeLocked));
                if (c.r[2].d[0] != 0) c.r[16].d[0] = 1;
            }
        }
    }

    c.f[4].u = LW(sp + 4);
    if (c.r[16].d[0] != 0) {
        // sliding: GroundForce = -dynamicfriction * (slip, vel.y), held to groundfriction at the easy settings; Slip = (slip, vel.y)
        fneg(c, 0, 21);
        fmul(c, 12, 21, 23);
        c.r[2].d[0] = 1;
        SB(self + kWheelSlipping, 1);
        fmul(c, 3, 0, 4);
        c.r[2].d[0] = sext(LW(self + kWheelCS));
        SW(self + kWheelGroundForce, c.f[12].u);
        c.f[2].u = LW(gp - 29308);
        SW(self + kWheelGroundForce + 4, c.f[3].u);
        c.r[1].d[0] = 0x3f800000, c.f[1].u = 0x3f800000;
        c.f[0].u = LW(c.r[2].w[0] + kCarStateDifficulty);
        fmul(c, 0, 0, 2);
        c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[1].f);
        if (fc(c)) {
            c.f[0].u = LW(gp - 29304);
            c.fcr31 = fcl_lt(c.fcr31, c.f[0].f, c.f[22].f);
            if (fc(c)) {
                fdiv(c, 0, 3, 22);
                fdiv(c, 1, 12, 22);
                SW(self + kWheelGroundForce + 4, c.f[0].u);
                SW(self + kWheelGroundForce, c.f[1].u);
            }
        }
        SW(self + kWheelSlip + 4, c.f[4].u);
        SW(self + kWheelSlip, c.f[23].u);
    } else {
        // rolling: GroundForce.x = AppliedTorque / WI->Radius; GroundForce.y = sign(vel.x) * GetLateralForce(the load, |slip_angle|),
        // against the slip angle; Slip = 0
        SB(self + kWheelSlipping, 0);
        c.r[2].d[0] = sext(LW(self + kWheelWI));
        c.f[0].u = LW(self + kWheelAppliedTorque);
        c.f[1].u = LW(c.r[2].w[0] + kWheelInfoRadius);
        c.f[2].u = LW(sp + 0);
        fdiv(c, 0, 0, 1);
        c.r[1].d[0] = sext(0xbf800000u), c.f[21].u = 0xbf800000u;
        c.f[22].u = 0;
        c.fcr31 = fcl_lt(c.fcr31, c.f[22].f, c.f[2].f);
        SW(self + kWheelGroundForce, c.f[0].u);
        if (fc(c)) c.r[1].d[0] = 0x3f800000, c.f[21].u = 0x3f800000;
        c.f[12].u = LW(gp - 19488);
        c.f[0].u = LW(self + kWheelZForce);
        fmul(c, 12, 12, 0);
        c.f[13].f = std::fabs(c.f[20].f);
        c.r[4].d[0] = c.r[17].d[0];
        c.r[31].d[0] = 0x1a4cdc;
        F_001a4d28(c);
        c.fcr31 = fcl_lt(c.fcr31, c.f[22].f, c.f[20].f);
        if (fc(c)) fneg(c, 0, 0);
        fmul(c, 0, 21, 0);
        SW(self + kWheelGroundForce + 4, c.f[0].u);
        SW(self + kWheelSlip + 4, 0), SW(self + kWheelSlip, 0);
    }
    c.r[31].d[0] = ld(sp + 128), c.r[18].d[0] = ld(sp + 112), c.r[17].d[0] = ld(sp + 96), c.r[16].d[0] = ld(sp + 80);
    c.f[24].u = LW(sp + 176), c.f[23].u = LW(sp + 168), c.f[22].u = LW(sp + 160), c.f[21].u = LW(sp + 152), c.f[20].u = LW(sp + 144);
    c.r[29].d[0] = sext(sp + 192);
}

// ---- PhysicsCar: the forces of a step, worked out together ----

const u32 kPCarBody = 24, kPCarSuspensions = 32, kPCarWheels = 48, kPCarDriveTrain = 68, kPCarCar = 84;
const u32 kBodyForceAccumulator = 240, kBodyMass = 280, kBodyInverseInertia = 328, kSuspensionPosition = 128;
const u32 kCarState = 52, kCarStateCollision = 18;

// void PhysicsCar::IterateForces(), 0x138f38: the clutch's and each wheel's first guess; then five times over, the body's
// acceleration from the outside force and the tyres' forces (along and about z, at each wheel's place), each rolling wheel's ground
// force corrected by it, and the clutch's; then each wheel's and the clutch's final force
//   DriveTrain->GuessClutchTorque(); for (i < 4) Wheels[i]->GuessGroundForce(0, Car->State->collision);
//   bTransposeMatrix(&m, &Body->State.R); bMulMatrixVector(&external_body_force, &m, &Body->ForceAccumulator);
//   for (int i = 0; i < 5; i++) {
//       bVector3 body_force = external_body_force; float moment = 0;
//       for (j < 4) { Wheels[j]->GetHorizontalGroundForceInCarFrame(&tire_force); body_force += tire_force;
//                     moment += pos.x * tire_force.y - pos.y * tire_force.x }  (pos: the suspension's place)
//       body_acc = body_force / Body->Mass; body_ang_acc = moment / (1 / Body->InverseInertia);
//       for (j < 4) if (!Wheels[j]->Slipping && !Wheels[j]->BrakeLocked)
//           Wheels[j]->ModifyGroundForce(body_acc + body_ang_acc x pos);
//       DriveTrain->ModifyClutchTorque();
//   }
//   for (i < 4) Wheels[i]->FinalizeGroundForce(i); DriveTrain->FinalizeClutchTorque();
void PhysicsCar_IterateForces(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 304;  // the frame: external_body_force at 0, m at 16, body_force at 80, tire_force and body_acc at
                                        // 96, wheel_acc at 112
    c.r[29].d[0] = sext(sp);
    SD(sp + 256, c.r[30].d[0]), SD(sp + 240, c.r[23].d[0]), SD(sp + 208, c.r[21].d[0]), SD(sp + 192, c.r[20].d[0]);
    SD(sp + 176, c.r[19].d[0]), SD(sp + 160, c.r[18].d[0]);
    c.r[19].d[0] = c.r[4].d[0];  // s3 = this
    const u32 self = c.r[19].w[0];
    SD(sp + 144, c.r[17].d[0]);
    c.r[21].d[0] = sext(self + kPCarWheels);
    SD(sp + 128, c.r[16].d[0]);
    c.r[18].d[0] = 3;
    SD(sp + 272, c.r[31].d[0]);
    c.r[23].d[0] = sext(self + kPCarSuspensions);
    SD(sp + 224, c.r[22].d[0]);
    c.r[16].d[0] = c.r[21].d[0];
    SW(sp + 296, c.f[21].u), SW(sp + 288, c.f[20].u);
    c.r[4].d[0] = sext(LW(self + kPCarDriveTrain));
    c.r[31].d[0] = 0x138f88;
    F_0018b948(c);  // GuessClutchTorque

    // each wheel's guess: GuessGroundForce(0, the car's collision flag)
    c.r[2].d[0] = sext(LW(c.r[19].w[0] + kPCarCar));
    c.r[20].d[0] = sext(sp + 16);
    c.r[30].d[0] = sext(sp + 96);
    c.r[3].d[0] = sext(LW(c.r[2].w[0] + kCarState));
    c.r[17].d[0] = (u64)(s64)(s8)LB(c.r[3].w[0] + kCarStateCollision);
    c.r[4].d[0] = sext(LW(c.r[16].w[0]));
    for (;;) {
        c.r[5].d[0] = 0;
        c.r[6].d[0] = c.r[17].d[0];
        c.r[16].d[0] = sext(c.r[16].w[0] + 4);
        c.r[31].d[0] = 0x138fb0;
        F_001a4930(c);
        c.r[18].d[0] = sext(c.r[18].w[0] - 1);
        if ((s64)c.r[18].d[0] < 0) break;
        c.r[4].d[0] = sext(LW(c.r[16].w[0]));
        if (g_irq_pending) ps2_take_interrupts(c);
    }

    // the outside force in the car's frame: bTransposeMatrix(&m, &Body->State.R); bMulMatrixVector(sp, &m, &Body->ForceAccumulator)
    c.r[5].d[0] = sext(LW(c.r[19].w[0] + kPCarBody));
    c.r[4].d[0] = c.r[20].d[0];
    c.r[1].d[0] = 0x3f800000, c.f[21].u = 0x3f800000;
    c.r[5].d[0] = sext(c.r[5].w[0] + kBodyR);
    c.r[31].d[0] = 0x138fd4;
    F_0025af20(c);
    c.r[6].d[0] = sext(LW(c.r[19].w[0] + kPCarBody));
    c.r[5].d[0] = c.r[20].d[0];
    c.r[4].d[0] = c.r[29].d[0];
    c.r[6].d[0] = sext(c.r[6].w[0] + kBodyForceAccumulator);
    c.r[31].d[0] = 0x138fe8;
    F_0019d368(c);
    c.r[3].d[0] = 0;  // i
    for (;;) {
        // body_force (80) = the outside force plus each tyre's; moment (f20) about z
        c.vf[1].q = LQ(sp + 0);
        c.f[20].u = 0;
        SQ(sp + 80, c.vf[1].q);
        c.r[22].d[0] = sext(c.r[3].w[0] + 1);
        c.r[17].d[0] = c.r[23].d[0];
        c.r[16].d[0] = c.r[21].d[0];
        c.r[18].d[0] = 3;
        for (;;) {
            c.r[4].d[0] = sext(LW(c.r[16].w[0]));
            c.r[5].d[0] = c.r[30].d[0];
            c.r[16].d[0] = sext(c.r[16].w[0] + 4);
            c.r[18].d[0] = sext(c.r[18].w[0] - 1);
            c.r[31].d[0] = 0x139024;
            F_001a5428(c);  // GetHorizontalGroundForceInCarFrame(&tire_force)
            c.vf[2].q = LQ(sp + 96);
            c.vf[1].q = LQ(sp + 80);
            c.r[2].d[0] = sext(LW(c.r[17].w[0]));
            vput(c, 1, 15, ee_add4(vget(c, 1), vget(c, 2)));  // VADD vf1, vf1, vf2
            SQ(sp + 80, c.vf[1].q);
            c.r[17].d[0] = sext(c.r[17].w[0] + 4);
            c.f[2].u = LW(c.r[2].w[0] + kSuspensionPosition);
            c.f[3].u = LW(sp + 100);
            c.f[1].u = LW(c.r[2].w[0] + kSuspensionPosition + 4);
            fmul(c, 2, 2, 3);
            c.f[0].u = LW(sp + 96);
            fmul(c, 1, 1, 0);
            fadd(c, 20, 20, 2);
            const bool more = (s64)c.r[18].d[0] >= 0;
            fsub(c, 20, 20, 1);
            if (!more) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
        // body_acc (96) = body_force / Mass; body_ang_acc (f20) = moment / (1 / InverseInertia)
        c.r[2].d[0] = sext(LW(c.r[19].w[0] + kPCarBody));
        c.r[20].d[0] = 1;
        c.f[0].u = LW(sp + 80);
        c.r[17].d[0] = c.r[23].d[0];
        c.f[2].u = LW(c.r[2].w[0] + kBodyMass);
        c.r[16].d[0] = c.r[21].d[0];
        c.f[1].u = LW(sp + 84);
        c.r[18].d[0] = 3;
        fdiv(c, 0, 0, 2);
        fdiv(c, 1, 1, 2);
        SW(sp + 96, c.f[0].u), SW(sp + 100, c.f[1].u);
        c.f[0].u = LW(c.r[2].w[0] + kBodyInverseInertia);
        fdiv(c, 0, 21, 0);
        fdiv(c, 20, 20, 0);
        for (;;) {
            // a wheel that rolls (neither slipping nor locked): ModifyGroundForce(&wheel_acc), the body's acceleration at its place
            c.r[4].d[0] = sext(LW(c.r[16].w[0]));
            c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[4].w[0] + kWheelSlipping);
            c.r[3].d[0] = 0;
            if (c.r[2].d[0] == 0) {
                c.r[2].d[0] = sext(LW(c.r[4].w[0] + kWheelBrakeLocked));
                c.r[3].d[0] = c.r[20].d[0];
                if (c.r[2].d[0] != 0) c.r[3].d[0] = 0;
            }
            c.r[5].d[0] = sext(c.r[29].w[0] + 112);
            if (c.r[3].d[0] != 0) {
                c.r[2].d[0] = sext(LW(c.r[17].w[0]));
                c.f[3].u = LW(sp + 96);
                c.f[1].u = LW(c.r[2].w[0] + kSuspensionPosition);
                c.f[2].u = LW(c.r[2].w[0] + kSuspensionPosition + 4);
                fmul(c, 1, 20, 1);
                c.f[0].u = LW(sp + 100);
                fmul(c, 2, 20, 2);
                fadd(c, 0, 0, 1);
                fsub(c, 3, 3, 2);
                SW(sp + 116, c.f[0].u), SW(sp + 112, c.f[3].u);
                c.r[31].d[0] = 0x1390f4;
                F_001a4e88(c);  // ModifyGroundForce
            }
            c.r[17].d[0] = sext(c.r[17].w[0] + 4);
            c.r[18].d[0] = sext(c.r[18].w[0] - 1);
            const bool more = (s64)c.r[18].d[0] >= 0;
            c.r[16].d[0] = sext(c.r[16].w[0] + 4);
            if (!more) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
        c.r[4].d[0] = sext(LW(c.r[19].w[0] + kPCarDriveTrain));
        c.r[31].d[0] = 0x13910c;
        F_0018baa0(c);  // ModifyClutchTorque
        c.r[3].d[0] = c.r[22].d[0];
        c.r[2].d[0] = (s64)c.r[3].d[0] < 5;
        c.r[16].d[0] = c.r[21].d[0];
        if (c.r[2].d[0] == 0) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }

    // each wheel's final force, then the clutch's
    c.r[18].d[0] = 0;
    c.r[4].d[0] = sext(LW(c.r[16].w[0]));
    for (;;) {
        c.r[5].d[0] = c.r[18].d[0];
        c.r[18].d[0] = sext(c.r[18].w[0] + 1);
        c.r[16].d[0] = sext(c.r[16].w[0] + 4);
        c.r[31].d[0] = 0x139138;
        F_001a4ee0(c);  // FinalizeGroundForce(i)
        c.r[2].d[0] = (s64)c.r[18].d[0] < 4;
        if (c.r[2].d[0] == 0) break;
        c.r[4].d[0] = sext(LW(c.r[16].w[0]));
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    c.r[4].d[0] = sext(LW(c.r[19].w[0] + kPCarDriveTrain));
    c.r[31].d[0] = 0x13914c;
    F_0018bc10(c);  // FinalizeClutchTorque
    c.r[31].d[0] = ld(sp + 272), c.r[30].d[0] = ld(sp + 256), c.r[23].d[0] = ld(sp + 240), c.r[22].d[0] = ld(sp + 224);
    c.r[21].d[0] = ld(sp + 208), c.r[20].d[0] = ld(sp + 192), c.r[19].d[0] = ld(sp + 176), c.r[18].d[0] = ld(sp + 160);
    c.r[17].d[0] = ld(sp + 144), c.r[16].d[0] = ld(sp + 128);
    c.f[21].u = LW(sp + 296), c.f[20].u = LW(sp + 288);
    c.r[29].d[0] = sext(sp + 304);
}

// ---- the Voronoi clip: VCVoronoiClip and VCWitness (voronoiclip.cpp) ----

}  // namespace

void F_001d00f8(Ctx &c);  // void VCTransformedFeature::TransformVertex(VCTransform *, VCVertex *)
void F_001d0168(Ctx &c);  // void VCTransformedFeature::TransformEdge(VCTransform *, VCEdge *)
void F_001d0228(Ctx &c);  // VCVoronoiClip::VCVoronoiClip()
void F_001d03b8(Ctx &c);  // VCFeature *VCVoronoiClip::ClipVertexPlanes(VCTransformedFeature *, bVector3 *, VCVoronoiPlane *, int)

namespace {

// VCVoronoiPlane (24 bytes): Padding, Plane {CompressedNormal[3] at 4, CompressedPlaneDistance at 16}, Neighbor at 20. A pointer to
// its Plane (4 on) is what the loops below keep, so from there the distance is at 12 and the neighbour at 16.
const u32 kVPlaneSize = 24, kVPlanePlane = 4, kPlaneDistance = 12, kPlaneNeighbor = 16, kVPlaneNeighbor = 20;
// VCFeature: Type, NumPlanes at 1. VCVertex: CompressedPosition at 4, pPlanes at 16. VCEdge: CompressedDirection[3] (shorts) at 2,
// pPlanes at 8. VCFace (24 bytes): Plane at 4 (normal 4, distance 16), pPlanes at 20. VCPolyhedron: NumFaces at 20, pFaces at 40.
const u32 kFeatureNumPlanes = 1, kVertexPosition = 4, kVertexPlanes = 16, kEdgeDirection = 2, kEdgePlanes = 8, kFacePlane = 4,
          kFacePlanes = 20, kFaceSize = 24, kPolyNumFaces = 20, kPolyFaces = 40;
// VCTransformedFeature: pFeature, Head at 16, Tail at 32, Edge at 48
const u32 kTFHead = 16, kTFTail = 32;
// VCVoronoiClip: LambdaMin, LambdaMax, NeighborMin, NeighborMax, Penetration
const u32 kClipLambdaMin = 0, kClipLambdaMax = 4, kClipNeighborMin = 8, kClipNeighborMax = 12, kClipPenetration = 16;
// VCWitness: SwitchState, F1, F2, P1, P2, CP1 at 32, CP2 at 48, Distance at 64
const u32 kWitF1 = 4, kWitF2 = 8, kWitP1 = 12, kWitP2 = 16, kWitCP1 = 32, kWitCP2 = 48, kWitDistance = 64;

// MMI as fMathE's fVector3 builds itself from three floats (PEXTLW, PCPYLD) and spreads a float over four lanes (PEXTLW twice)
GPR pextlw(const GPR &s, const GPR &t)
{
    GPR d;
    d.w[0] = t.w[0], d.w[1] = s.w[0], d.w[2] = t.w[1], d.w[3] = s.w[1];
    return d;
}
GPR pcpyld(const GPR &s, const GPR &t)
{
    GPR d;
    d.d[0] = t.d[0], d.d[1] = s.d[0];
    return d;
}
const GPR kZeroGPR = {};
void flt(Ctx &c, int s, int t) { c.fcr31 = fcl_lt(c.fcr31, c.f[s].f, c.f[t].f); }
// fMathE's dot product on the VU0 less the plane's distance: VMUL.xyz d, n, p; VADDy.x r, d, d; VADDz.x r, r, d; then the distance
// (QMTC2 into vf[dist]) and VSUBx.x r, r, dist; the register numbers are the retail function's at each place
void vmul_xyz(Ctx &c, int d, int s, int t) { vput(c, d, 0xe, ee_mul4(vget(c, s), vget(c, t))); }
void vadd_bc_x(Ctx &c, int d, int s, int t, int lane) { vput(c, d, 0x8, ee_add4(vget(c, s), vf_splat(c.vf[t].f[lane]))); }
void vsub_bc_x(Ctx &c, int d, int s, int t, int lane) { vput(c, d, 0x8, ee_sub4(vget(c, s), vf_splat(c.vf[t].f[lane]))); }
void vsub_w0(Ctx &c, int d) { vput(c, d, 0x1, ee_sub4(vget(c, d), vget(c, d))); }  // VSUB.w d, d, d: fVector3's w = 0
// int VCVoronoiClip::ClipPlanes(VCTransformedFeature *edge, VCVoronoiPlane *planes, int num_planes), 0x1d0250: what is left of the
// edge inside every plane, as LambdaMin..LambdaMax along it from the tail, and the planes' neighbours where it leaves; 0 when nothing is
//   for (int i = 0; i < num_planes; i++) {
//       float tail = planes[i].Plane.Distance(edge->Tail), head = planes[i].Plane.Distance(edge->Head);
//       if (tail < 0) {
//           if (head < 0) { NeighborMin = NeighborMax = planes[i].Neighbor; return 0; }
//           float lambda = tail / (tail - head);
//           if (LambdaMin < lambda) { LambdaMin = lambda; NeighborMin = planes[i].Neighbor; if (LambdaMax < lambda) return 0; }
//       } else if (head < 0) {
//           float lambda = tail / (tail - head);
//           if (lambda < LambdaMax) { LambdaMax = lambda; NeighborMax = planes[i].Neighbor; if (lambda < LambdaMin) return 0; }
//       }
//   }
//   return 1;
void VCVoronoiClip_ClipPlanes(Ctx &c)
{
    c.r[8].d[0] = c.r[4].d[0];  // t0 = this
    c.r[9].d[0] = 0;            // i
    if ((s64)c.r[7].d[0] <= 0) {
        c.r[2].d[0] = 1;
        return;
    }
    c.f[3].u = 0;
    c.r[6].d[0] = sext(c.r[6].w[0] + kVPlanePlane);
    for (;;) {
        const u32 self = c.r[8].w[0], edge = c.r[5].w[0], plane = c.r[6].w[0];
        c.f[2].u = LW(plane);
        c.vf[3].q = LQ(edge + kTFTail);
        c.f[1].u = LW(plane + 4);
        vsub_w0(c, 3);
        c.f[0].u = LW(plane + 8);
        c.vf[1].q = LQ(edge + kTFHead);
        c.r[3].d[0] = sext(c.f[2].u);
        vsub_w0(c, 1);
        c.r[2].d[0] = sext(c.f[1].u);
        c.r[4] = pextlw(c.r[2], c.r[3]);
        c.r[10].d[0] = sext(c.f[0].u);
        c.r[2] = pextlw(kZeroGPR, c.r[10]);
        c.r[3].d[0] = sext(LW(plane + kPlaneDistance));
        c.r[10] = pcpyld(c.r[2], c.r[4]);  // the normal
        c.r[3] = pextlw(c.r[3], c.r[3]);
        c.vf[4].q = c.r[10].q;
        c.r[3] = pextlw(c.r[3], c.r[3]);  // the distance, four lanes
        vmul_xyz(c, 3, 4, 3);
        vmul_xyz(c, 4, 4, 1);
        vadd_bc_x(c, 2, 3, 3, 1);
        c.vf[1].q = c.r[3].q;
        vadd_bc_x(c, 2, 2, 3, 2);
        vsub_bc_x(c, 2, 2, 1, 0);
        c.r[2].q = c.vf[2].q;
        vadd_bc_x(c, 1, 4, 4, 1);
        c.f[2].u = c.r[2].w[0];  // tail
        vadd_bc_x(c, 1, 1, 4, 2);
        c.vf[2].q = c.r[3].q;
        flt(c, 2, 3);
        vsub_bc_x(c, 1, 1, 2, 0);
        c.r[2].q = c.vf[1].q;
        c.f[0].u = c.r[2].w[0];  // head
        if (fc(c)) {
            flt(c, 0, 3);
            if (fc(c)) {
                c.r[4].d[0] = sext(LW(plane + kPlaneNeighbor));
                c.r[2].d[0] = 0;
                SW(self + kClipNeighborMin, c.r[4].w[0]);
                c.r[3].d[0] = sext(LW(plane + kPlaneNeighbor));
                SW(self + kClipNeighborMax, c.r[3].w[0]);
                return;
            }
            c.f[0].f = ee_sub(c.f[2].f, c.f[0].f);
            c.f[1].u = LW(self + kClipLambdaMin);
            c.f[2].f = ee_div(c.f[2].f, c.f[0].f);  // lambda
            flt(c, 1, 2);
            if (fc(c)) {
                c.f[0].u = LW(self + kClipLambdaMax);
                c.r[2].d[0] = sext(LW(plane + kPlaneNeighbor));
                flt(c, 0, 2);
                SW(self + kClipLambdaMin, c.f[2].u);
                SW(self + kClipNeighborMin, c.r[2].w[0]);
                c.r[9].d[0] = sext(c.r[9].w[0] + 1);
                if (fc(c)) {
                    c.r[2].d[0] = 0;
                    return;
                }
            } else {
                c.r[9].d[0] = sext(c.r[9].w[0] + 1);
            }
        } else {
            flt(c, 0, 3);
            if (!fc(c)) {
                c.r[9].d[0] = sext(c.r[9].w[0] + 1);
            } else {
                c.f[0].f = ee_sub(c.f[2].f, c.f[0].f);
                c.f[1].u = LW(self + kClipLambdaMax);
                c.f[2].f = ee_div(c.f[2].f, c.f[0].f);  // lambda
                flt(c, 2, 1);
                if (!fc(c)) {
                    c.r[9].d[0] = sext(c.r[9].w[0] + 1);
                } else {
                    c.f[0].u = LW(self + kClipLambdaMin);
                    c.r[2].d[0] = sext(LW(plane + kPlaneNeighbor));
                    flt(c, 2, 0);
                    SW(self + kClipLambdaMax, c.f[2].u);
                    SW(self + kClipNeighborMax, c.r[2].w[0]);
                    if (g_irq_pending) ps2_take_interrupts(c);  // the generated code's branch back
                    c.r[9].d[0] = sext(c.r[9].w[0] + 1);
                    if (fc(c)) {
                        c.r[2].d[0] = 0;
                        return;
                    }
                }
            }
        }
        c.r[2].d[0] = (s64)c.r[9].d[0] < (s64)c.r[7].d[0];
        c.r[6].d[0] = sext(c.r[6].w[0] + kVPlaneSize);
        if (c.r[2].d[0] == 0) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }
    c.r[2].d[0] = 1;
}

// One Voronoi plane against a transformed point, as the CheckVertex functions' loops have it: plane = &planes[i].Plane in r2 (the loop
// worked it out by MULT into r[prod]), the point in vf2 already (w 0); MFC1 of y, x into r[ry], r[rx], z into r[rz] and the distance
// spread in r3; the result in f0 (and in r2 and vf1). order: 0 = x, y, z loads as CheckVertexVertex's first loop, 1 = y, x, z as its
// second
void vertex_plane_distance(Ctx &c, int order, int ry, int rx, int rz)
{
    const u32 plane = c.r[2].w[0];
    if (order == 0) {
        c.f[2].u = LW(plane);
        c.r[3].d[0] = sext(LW(plane + kPlaneDistance));
        c.f[1].u = LW(plane + 4);
    } else {
        c.f[1].u = LW(plane + 4);
        c.r[3].d[0] = sext(LW(plane + kPlaneDistance));
        c.f[2].u = LW(plane);
    }
    c.r[3] = pextlw(c.r[3], c.r[3]);
    c.f[0].u = LW(plane + 8);
    c.r[3] = pextlw(c.r[3], c.r[3]);
    c.r[ry].d[0] = sext(c.f[1].u);
    c.r[rx].d[0] = sext(c.f[2].u);
    c.r[4] = pextlw(c.r[ry], c.r[rx]);
    c.r[rz].d[0] = sext(c.f[0].u);
    c.r[2] = pextlw(kZeroGPR, c.r[rz]);
    c.r[2] = pcpyld(c.r[2], c.r[4]);
    c.vf[1].q = c.r[2].q;
    vmul_xyz(c, 2, 1, 2);
    vadd_bc_x(c, 1, 2, 2, 1);
    vadd_bc_x(c, 1, 1, 2, 2);
    c.vf[2].q = c.r[3].q;
    vsub_bc_x(c, 1, 1, 2, 0);
    c.r[2].q = c.vf[1].q;
    c.f[0].u = c.r[2].w[0];
}

// SetFeature(which, f) (VoronoiClip.hpp:480): the first feature is F1 when SwitchState is 1, the second F1 when it is 2, else F2
void set_feature(u32 self, u32 is_f1, u32 f) { SW(self + (is_f1 ? kWitF1 : kWitF2), f); }

// VCStatus VCWitness::CheckVertexVertex(VCTransform *t1, VCTransform *t2, VCTransformedFeature *f1, VCTransformedFeature *f2), 0x1d0a38
//   VCVertex *v1 = first feature, *v2 = second;
//   f1->TransformVertex(t1, v1);
//   for (int i = 0; i < v2->NumPlanes; i++)
//       if (v2->pPlanes[i].Plane.Distance(f1->Head) < 0) { second feature = v2->pPlanes[i].Neighbor; return VC_CONTINUE; }
//   f2->TransformVertex(t2, v2);
//   for (int i = 0; i < v1->NumPlanes; i++)
//       if (v1->pPlanes[i].Plane.Distance(f2->Head) < 0) { first feature = v1->pPlanes[i].Neighbor; return VC_CONTINUE; }
//   Distance = bDistance(v1's position, f2->Head);
//   first CP = v1's position; second CP = v2's position;
//   return epsilon < Distance ? VC_DISJOINT : VC_PENETRATION;
void VCWitness_CheckVertexVertex(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 144;  // v1's position at 0, v2's at 16
    c.r[29].d[0] = sext(sp);
    c.r[2].d[0] = 1;
    SD(sp + 112, c.r[21].d[0]), SD(sp + 96, c.r[20].d[0]);
    c.r[21].d[0] = c.r[6].d[0];  // t2
    SD(sp + 48, c.r[17].d[0]);
    c.r[20].d[0] = c.r[8].d[0];  // f2
    SD(sp + 32, c.r[16].d[0]);
    c.r[17].d[0] = c.r[7].d[0];  // f1
    SD(sp + 128, c.r[31].d[0]);
    c.r[16].d[0] = c.r[4].d[0];  // this
    SD(sp + 80, c.r[19].d[0]), SD(sp + 64, c.r[18].d[0]);
    const u32 self = c.r[16].w[0];
    c.r[9].d[0] = sext(LW(self));  // SwitchState
    c.r[3].d[0] = c.r[9].d[0];
    c.r[18].d[0] = sext(LW(self + (c.r[9].d[0] == 1 ? kWitF1 : kWitF2)));  // v1
    c.r[2].d[0] = 2;
    c.r[19].d[0] = sext(LW(self + (c.r[3].d[0] != 2 ? kWitF2 : kWitF1)));  // v2
    c.r[4].d[0] = c.r[17].d[0];
    c.r[6].d[0] = c.r[18].d[0];
    c.r[31].d[0] = 0x1d0aa0;
    F_001d00f8(c);  // f1->TransformVertex(t1, v1)

    c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[19].w[0] + kFeatureNumPlanes);
    c.r[5].d[0] = 0;
    if ((s64)c.r[2].d[0] > 0) {
        c.r[7].d[0] = sext(LW(c.r[19].w[0] + kVertexPlanes));
        c.vf[3].q = LQ(c.r[17].w[0] + kTFHead);
        c.r[2].d[0] = kVPlaneSize;
        for (;;) {
            c.vf[2].q = c.vf[3].q;
            c.r[6].d[0] = opl_mult(c, c.r[5].w[0], c.r[2].w[0], 0);
            vsub_w0(c, 2);
            c.f[3].u = 0;
            c.r[2].d[0] = sext(c.r[6].w[0] + c.r[7].w[0]);
            c.r[2].d[0] = sext(c.r[2].w[0] + kVPlanePlane);
            vertex_plane_distance(c, 0, 2, 8, 10);
            flt(c, 0, 3);
            c.r[2].d[0] = sext(c.r[6].w[0] + c.r[7].w[0]);
            if (fc(c)) {
                c.r[4].d[0] = sext(LW(c.r[16].w[0]));
                c.r[3].d[0] = 2;
                c.r[2].d[0] = sext(LW(c.r[2].w[0] + kVPlaneNeighbor));
                set_feature(c.r[16].w[0], c.r[4].d[0] == c.r[3].d[0], c.r[2].w[0]);
                c.r[2].d[0] = 0;
                goto out;
            }
            c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[19].w[0] + kFeatureNumPlanes);
            c.r[5].d[0] = sext(c.r[5].w[0] + 1);
            const bool more = (s64)c.r[5].d[0] < (s64)c.r[2].d[0];
            c.r[2].d[0] = kVPlaneSize;
            if (!more) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
    }

    c.r[5].d[0] = c.r[21].d[0];
    c.r[4].d[0] = c.r[20].d[0];
    c.r[6].d[0] = c.r[19].d[0];
    c.r[31].d[0] = 0x1d0b78;
    F_001d00f8(c);  // f2->TransformVertex(t2, v2)

    c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[18].w[0] + kFeatureNumPlanes);
    c.r[5].d[0] = 0;
    c.r[8].d[0] = LB(c.r[18].w[0] + kFeatureNumPlanes);
    if ((s64)c.r[2].d[0] > 0) {
        c.r[9].d[0] = sext(LW(c.r[16].w[0]));
        c.vf[3].q = LQ(c.r[20].w[0] + kTFHead);
        c.r[7].d[0] = sext(LW(c.r[18].w[0] + kVertexPlanes));
        c.r[2].d[0] = kVPlaneSize;
        for (;;) {
            c.vf[2].q = c.vf[3].q;
            c.r[6].d[0] = opl_mult(c, c.r[5].w[0], c.r[2].w[0], 0);
            vsub_w0(c, 2);
            c.f[3].u = 0;
            c.r[2].d[0] = sext(c.r[6].w[0] + c.r[7].w[0]);
            c.r[2].d[0] = sext(c.r[2].w[0] + kVPlanePlane);
            vertex_plane_distance(c, 1, 10, 2, 10);
            flt(c, 0, 3);
            c.r[2].d[0] = sext(c.r[6].w[0] + c.r[7].w[0]);
            if (fc(c)) {
                c.r[3].d[0] = 1;
                c.r[2].d[0] = sext(LW(c.r[2].w[0] + kVPlaneNeighbor));
                set_feature(c.r[16].w[0], c.r[9].d[0] == c.r[3].d[0], c.r[2].w[0]);
                c.r[2].d[0] = 0;
                goto out;
            }
            c.r[2].d[0] = sext(c.r[8].w[0] << 24);
            c.r[5].d[0] = sext(c.r[5].w[0] + 1);
            c.r[2].d[0] = sext((u32)((s32)c.r[2].w[0] >> 24));
            const bool more = (s64)c.r[5].d[0] < (s64)c.r[2].d[0];
            c.r[2].d[0] = kVPlaneSize;
            if (!more) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
        c.f[0].u = LW(c.r[18].w[0] + kVertexPosition);
    } else {
        c.r[9].d[0] = sext(LW(c.r[16].w[0]));
        c.f[0].u = LW(c.r[18].w[0] + kVertexPosition);
    }

    {
        // Distance = bDistance(v1's position, f2->Head): VSUB.xyzw, VMUL.xyz, VADDy.x, VADDz.x, SQRT.S
        const u32 v1 = c.r[18].w[0], v2 = c.r[19].w[0], self = c.r[16].w[0];
        c.vf[2].q = LQ(c.r[20].w[0] + kTFHead);
        c.f[2].u = LW(v1 + kVertexPosition + 8);
        c.f[1].u = LW(v1 + kVertexPosition + 4);
        SW(sp + 0, c.f[0].u), SW(sp + 4, c.f[1].u), SW(sp + 8, c.f[2].u);
        c.vf[1].q = LQ(sp + 0);
        vput(c, 1, 0xf, ee_sub4(vget(c, 1), vget(c, 2)));
        vmul_xyz(c, 1, 1, 1);
        vadd_bc_x(c, 2, 1, 1, 1);
        vadd_bc_x(c, 2, 2, 1, 2);
        c.r[8].q = c.vf[2].q;
        c.f[0].u = c.r[8].w[0];
        c.f[0].f = ee_sqrt(c.f[0].f);
        SW(self + kWitDistance, c.f[0].u);
        // the first CP is v1's position, the second v2's
        c.r[3].d[0] = c.r[9].d[0] ^ 1;
        c.r[4].d[0] = sext(self + kWitCP1);
        c.r[2].d[0] = sext(self + kWitCP2);
        c.vf[1].q = LQ(sp + 0);
        if (c.r[3].d[0] == 0) c.r[2].d[0] = c.r[4].d[0];
        SQ(c.r[2].w[0], c.vf[1].q);
        c.r[3].d[0] = sext(self + kWitCP2);
        c.f[0].u = LW(v2 + kVertexPosition);
        c.r[5].d[0] = 2;
        c.f[1].u = LW(v2 + kVertexPosition + 4);
        c.r[2].d[0] = sext(LW(self));
        c.f[2].u = LW(v2 + kVertexPosition + 8);
        SW(sp + 20, c.f[1].u);
        c.r[2].d[0] ^= 2;
        SW(sp + 16, c.f[0].u);
        if (c.r[2].d[0] == 0) c.r[3].d[0] = c.r[4].d[0];
        SW(sp + 24, c.f[2].u);
        c.vf[1].q = LQ(sp + 16);
        c.f[1].u = LW(c.r[28].w[0] - 28452);  // epsilon
        SQ(c.r[3].w[0], c.vf[1].q);
        c.f[0].u = LW(self + kWitDistance);
        flt(c, 1, 0);
        if (fc(c)) c.r[5].d[0] = 1;
        c.r[2].d[0] = c.r[5].d[0];
    }
out:
    c.r[31].d[0] = LD(sp + 128), c.r[21].d[0] = LD(sp + 112), c.r[20].d[0] = LD(sp + 96), c.r[19].d[0] = LD(sp + 80);
    c.r[18].d[0] = LD(sp + 64), c.r[17].d[0] = LD(sp + 48), c.r[16].d[0] = LD(sp + 32);
    c.r[29].d[0] = sext(sp + 144);
}

// VCStatus VCWitness::CheckVertexEdge(VCTransform *t1, VCTransform *t2, VCTransformedFeature *f1, VCTransformedFeature *f2), 0x1d0d30
//   VCVertex *v = first feature; VCEdge *e = second;
//   f1->TransformVertex(t1, v);
//   for (int i = 0; i < 4; i++)
//       if (e->pPlanes[i].Plane.Distance(f1->Head) < 0) { second feature = e->pPlanes[i].Neighbor; return VC_CONTINUE; }
//   f2->TransformEdge(t2, e);
//   VCVoronoiClip clip;
//   bVector3 position = v's position;
//   if (VCFeature *f = clip.ClipVertexPlanes(f2, &position, v->pPlanes, v->NumPlanes)) { first feature = f; return VC_CONTINUE; }
//   if (clip.Penetration) { Distance = 0; first CP = position; second CP = f1->Head; return VC_PENETRATION; }
//   first CP = v's position (fVector3);
//   second CP = the point of e nearest f1->Head: its vertex (e->pPlanes[0].Neighbor) plus the direction (shorts * 1/32768) times
//               dot(Head - vertex, direction);
//   Distance = bDistance(f1->Head, second CP); return VC_DISJOINT;
void VCWitness_CheckVertexEdge(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 160;  // clip at 0, position at 32
    c.r[29].d[0] = sext(sp);
    c.r[2].d[0] = 1;
    SD(sp + 128, c.r[21].d[0]), SD(sp + 112, c.r[20].d[0]);
    c.r[21].d[0] = c.r[6].d[0];  // t2
    SD(sp + 96, c.r[19].d[0]);
    c.r[20].d[0] = c.r[8].d[0];  // f2
    SD(sp + 48, c.r[16].d[0]), SD(sp + 144, c.r[31].d[0]);
    c.r[16].d[0] = c.r[4].d[0];  // this
    SD(sp + 80, c.r[18].d[0]), SD(sp + 64, c.r[17].d[0]);
    {
        const u32 self = c.r[16].w[0];
        c.r[3].d[0] = sext(LW(self));
        c.r[19].d[0] = c.r[7].d[0];  // f1
        c.r[17].d[0] = sext(LW(self + (c.r[3].d[0] == 1 ? kWitF1 : kWitF2)));  // v
        c.r[2].d[0] = 2;
        c.r[18].d[0] = sext(LW(self + (c.r[3].d[0] != 2 ? kWitF2 : kWitF1)));  // e
    }
    c.r[4].d[0] = c.r[19].d[0];
    c.r[6].d[0] = c.r[17].d[0];
    c.r[31].d[0] = 0x1d0d94;
    F_001d00f8(c);  // f1->TransformVertex(t1, v)

    c.f[3].u = 0;
    c.vf[3].q = LQ(c.r[19].w[0] + kTFHead);
    c.r[5].d[0] = sext(LW(c.r[18].w[0] + kEdgePlanes));
    c.r[7].d[0] = 2;
    c.r[6].d[0] = 0;
    for (;;) {
        const u32 plane = c.r[5].w[0];  // &e->pPlanes[i]
        c.f[2].u = LW(plane + kVPlanePlane);
        c.vf[2].q = c.vf[3].q;
        c.f[1].u = LW(plane + kVPlanePlane + 4);
        vsub_w0(c, 2);
        c.f[0].u = LW(plane + kVPlanePlane + 8);
        c.r[2].d[0] = sext(c.f[1].u);
        c.r[3].d[0] = sext(c.f[2].u);
        c.r[4] = pextlw(c.r[2], c.r[3]);
        c.r[9].d[0] = sext(c.f[0].u);
        c.r[2] = pextlw(kZeroGPR, c.r[9]);
        c.r[3].d[0] = sext(LW(plane + kVPlanePlane + kPlaneDistance));
        c.r[2] = pcpyld(c.r[2], c.r[4]);
        c.r[3] = pextlw(c.r[3], c.r[3]);
        c.vf[1].q = c.r[2].q;
        c.r[3] = pextlw(c.r[3], c.r[3]);
        vmul_xyz(c, 2, 1, 2);
        vadd_bc_x(c, 1, 2, 2, 1);
        vadd_bc_x(c, 1, 1, 2, 2);
        c.vf[2].q = c.r[3].q;
        vsub_bc_x(c, 1, 1, 2, 0);
        c.r[2].q = c.vf[1].q;
        c.f[0].u = c.r[2].w[0];
        flt(c, 0, 3);
        if (fc(c)) {
            c.r[2].d[0] = sext(LW(c.r[16].w[0]));
            c.r[3].d[0] = sext(LW(plane + kVPlaneNeighbor));
            set_feature(c.r[16].w[0], c.r[2].d[0] == c.r[7].d[0], c.r[3].w[0]);
            c.r[2].d[0] = 0;
            goto out;
        }
        c.r[6].d[0] = sext(c.r[6].w[0] + 1);
        c.r[2].d[0] = (s64)c.r[6].d[0] < 4;
        c.r[5].d[0] = sext(c.r[5].w[0] + kVPlaneSize);
        if (c.r[2].d[0] == 0) break;
        if (g_irq_pending) ps2_take_interrupts(c);
    }

    c.r[5].d[0] = c.r[21].d[0];
    c.r[4].d[0] = c.r[20].d[0];
    c.r[6].d[0] = c.r[18].d[0];
    c.r[31].d[0] = 0x1d0e54;
    F_001d0168(c);  // f2->TransformEdge(t2, e)
    c.r[4].d[0] = c.r[29].d[0];
    c.r[31].d[0] = 0x1d0e5c;
    F_001d0228(c);  // VCVoronoiClip clip
    {
        const u32 v = c.r[17].w[0];
        c.f[2].u = LW(v + kVertexPosition);
        c.r[5].d[0] = c.r[20].d[0];
        c.f[1].u = LW(v + kVertexPosition + 4);
        c.r[4].d[0] = c.r[29].d[0];
        c.f[0].u = LW(v + kVertexPosition + 8);
        c.r[6].d[0] = sext(sp + 32);
        SW(sp + 32, c.f[2].u), SW(sp + 36, c.f[1].u), SW(sp + 40, c.f[0].u);
        c.r[7].d[0] = sext(LW(v + kVertexPlanes));
        c.r[8].d[0] = (u64)(s64)(s8)LB(v + kFeatureNumPlanes);
        c.r[31].d[0] = 0x1d0e8c;
        F_001d03b8(c);  // clip.ClipVertexPlanes(f2, &position, v->pPlanes, v->NumPlanes)
    }
    c.r[4].d[0] = c.r[2].d[0];
    c.r[2].d[0] = 1;
    if (c.r[4].d[0] != 0) {
        c.r[3].d[0] = sext(LW(c.r[16].w[0]));
        set_feature(c.r[16].w[0], c.r[3].d[0] == c.r[2].d[0], c.r[4].w[0]);
        c.r[2].d[0] = 0;
        goto out;
    }
    c.r[2].d[0] = sext(LW(sp + kClipPenetration));
    c.r[5].d[0] = sext(c.r[16].w[0] + kWitCP1);
    if (c.r[2].d[0] != 0) {
        const u32 self = c.r[16].w[0];
        c.r[2].d[0] = sext(LW(self));
        SW(self + kWitDistance, 0);
        c.r[3].d[0] = sext(self + kWitCP2);
        c.r[2].d[0] ^= 1;
        c.vf[1].q = LQ(sp + 32);
        if (c.r[2].d[0] == 0) c.r[3].d[0] = c.r[5].d[0];
        c.r[4].d[0] = sext(self + kWitCP2);
        SQ(c.r[3].w[0], c.vf[1].q);
        c.r[2].d[0] = 2;
        c.r[3].d[0] = sext(LW(self));
        c.vf[1].q = LQ(c.r[19].w[0] + kTFHead);
        c.r[3].d[0] ^= 2;
        if (c.r[3].d[0] == 0) c.r[4].d[0] = c.r[5].d[0];
        SQ(c.r[4].w[0], c.vf[1].q);
        goto out;
    }
    {
        const u32 self = c.r[16].w[0], v = c.r[17].w[0], e = c.r[18].w[0];
        // the first CP: v's position as an fVector3 (w 0), stored whole
        c.f[1].u = LW(v + kVertexPosition + 8);
        c.r[8].d[0] = sext(self + kWitCP1);
        c.f[2].u = LW(v + kVertexPosition);
        c.r[5].d[0] = sext(self + kWitCP2);
        c.f[0].u = LW(v + kVertexPosition + 4);
        c.r[4].d[0] = sext(LW(self));
        c.r[3].d[0] = sext(c.f[1].u);
        c.r[2] = pextlw(kZeroGPR, c.r[3]);
        c.r[6].d[0] = sext(c.f[0].u);
        c.r[7].d[0] = sext(c.f[2].u);
        c.r[4].d[0] ^= 1;
        c.r[3] = pextlw(c.r[6], c.r[7]);
        if (c.r[4].d[0] == 0) c.r[5].d[0] = c.r[8].d[0];
        c.r[2] = pcpyld(c.r[2], c.r[3]);
        lui_mtc1(c, 6, 0x39000000);  // 1/32768
        SQ(c.r[5].w[0], c.r[2].q);
        c.r[7].d[0] = sext(self + kWitCP2);
        // the second CP: the vertex at the edge's start plus its direction times dot(Head - start, direction)
        c.r[2].d[0] = (u64)(s64)(s16)LH(e + kEdgeDirection + 4);
        c.vf[3].q = LQ(c.r[19].w[0] + kTFHead);
        c.r[5].d[0] = sext(LW(e + kEdgePlanes));
        vsub_w0(c, 3);
        c.f[5].u = c.r[2].w[0];
        c.f[5].f = (float)(s32)c.f[5].u;
        c.r[4].d[0] = (u64)(s64)(s16)LH(e + kEdgeDirection);
        c.r[2].d[0] = sext(LW(c.r[5].w[0] + kVPlaneNeighbor));  // the start: pPlanes[0].Neighbor
        c.r[6].d[0] = c.r[7].d[0];
        c.r[3].d[0] = (u64)(s64)(s16)LH(e + kEdgeDirection + 2);
        c.f[2].u = c.r[4].w[0];
        c.f[2].f = (float)(s32)c.f[2].u;
        const u32 start = c.r[2].w[0];
        c.f[3].u = LW(start + kVertexPosition + 8);
        c.f[5].f = ee_mul(c.f[5].f, c.f[6].f);
        c.f[1].u = c.r[3].w[0];
        c.f[1].f = (float)(s32)c.f[1].u;
        c.f[0].u = LW(start + kVertexPosition + 4);
        c.f[4].u = LW(start + kVertexPosition);
        c.f[2].f = ee_mul(c.f[2].f, c.f[6].f);
        c.r[9].d[0] = sext(c.f[3].u);
        c.r[4] = pextlw(kZeroGPR, c.r[9]);
        c.r[3].d[0] = sext(c.f[0].u);
        c.r[9].d[0] = sext(c.f[4].u);
        c.f[1].f = ee_mul(c.f[1].f, c.f[6].f);
        c.r[2] = pextlw(c.r[3], c.r[9]);
        c.r[3] = pcpyld(c.r[4], c.r[2]);
        c.r[9].d[0] = sext(c.f[2].u);
        c.vf[4].q = c.r[3].q;  // the start
        c.r[5].d[0] = sext(LW(self));
        c.r[4].d[0] = sext(c.f[1].u);
        vput(c, 3, 0xe, ee_sub4(vget(c, 3), vget(c, 4)));
        c.r[3] = pextlw(c.r[4], c.r[9]);
        c.r[5].d[0] ^= 2;
        c.r[4].d[0] = sext(c.f[5].u);
        if (c.r[5].d[0] == 0) c.r[7].d[0] = c.r[8].d[0];
        c.r[2] = pextlw(kZeroGPR, c.r[4]);
        c.r[9] = pcpyld(c.r[2], c.r[3]);
        c.vf[2].q = c.r[9].q;  // the direction
        vmul_xyz(c, 3, 3, 2);
        vadd_bc_x(c, 1, 3, 3, 1);
        vadd_bc_x(c, 1, 1, 3, 2);
        vput(c, 2, 0xe, ee_mul4(vget(c, 2), vf_splat(c.vf[1].f[0])));
        vput(c, 4, 0xe, ee_add4(vget(c, 4), vget(c, 2)));
        SQ(c.r[7].w[0], c.vf[4].q);
        // Distance = bDistance(f1->Head, second CP)
        c.r[2].d[0] = sext(LW(self));
        c.vf[2].q = LQ(c.r[19].w[0] + kTFHead);
        c.r[2].d[0] ^= 2;
        if (c.r[2].d[0] == 0) c.r[6].d[0] = c.r[8].d[0];
        c.vf[1].q = LQ(c.r[6].w[0]);
        vput(c, 2, 0xf, ee_sub4(vget(c, 2), vget(c, 1)));
        vmul_xyz(c, 2, 2, 2);
        vadd_bc_x(c, 1, 2, 2, 1);
        vadd_bc_x(c, 1, 1, 2, 2);
        c.r[2].q = c.vf[1].q;
        c.f[0].u = c.r[2].w[0];
        c.f[0].f = ee_sqrt(c.f[0].f);
        SW(self + kWitDistance, c.f[0].u);
        c.r[2].d[0] = 1;
    }
out:
    c.r[31].d[0] = LD(sp + 144), c.r[21].d[0] = LD(sp + 128), c.r[20].d[0] = LD(sp + 112), c.r[19].d[0] = LD(sp + 96);
    c.r[18].d[0] = LD(sp + 80), c.r[17].d[0] = LD(sp + 64), c.r[16].d[0] = LD(sp + 48);
    c.r[29].d[0] = sext(sp + 160);
}

// A face's plane against f1->Head in vf2 (w 0 already), as CheckVertexFace's loops load it: r[pl] is the Plane, loaded y-first
// (CheckVertexFace's first loop) and the result in f0 (r2, vf1)
void face_plane_distance(Ctx &c)
{
    const u32 plane = c.r[2].w[0];
    c.f[2].u = LW(plane);
    c.r[3].d[0] = sext(LW(plane + kPlaneDistance));
    c.f[1].u = LW(plane + 4);
    c.r[3] = pextlw(c.r[3], c.r[3]);
    c.f[0].u = LW(plane + 8);
    c.r[3] = pextlw(c.r[3], c.r[3]);
    c.r[9].d[0] = sext(c.f[1].u);
    c.r[13].d[0] = sext(c.f[2].u);
    c.r[4] = pextlw(c.r[9], c.r[13]);
    c.r[9].d[0] = sext(c.f[0].u);
    c.r[2] = pextlw(kZeroGPR, c.r[9]);
    c.r[2] = pcpyld(c.r[2], c.r[4]);
    c.vf[1].q = c.r[2].q;
    vmul_xyz(c, 2, 1, 2);
    vadd_bc_x(c, 1, 2, 2, 1);
    vadd_bc_x(c, 1, 1, 2, 2);
    c.vf[2].q = c.r[3].q;
    vsub_bc_x(c, 1, 1, 2, 0);
    c.r[2].q = c.vf[1].q;
    c.f[0].u = c.r[2].w[0];
}

// fMathE's point minus a multiple of a normal (VCWitness::CheckVertexFace's second CP): vf2 = Head (w 0), vf1 = the normal from MMI,
// VMULi.xyz vf1, vf1, I with I = -d, VADD.xyz vf2, vf2, vf1, stored whole
void set_i(Ctx &c, u32 bits)
{
    FPR f;
    f.u = bits;
    c.vi_i = f.f;
}

// VCStatus VCWitness::CheckVertexFace(VCTransform *t1, VCTransform *t2, VCTransformedFeature *f1, VCTransformedFeature *f2), 0x1d1068
//   VCVertex *v = first feature; VCFace *f = second;
//   f1->TransformVertex(t1, v);
//   the face's side planes: the one f1->Head is furthest outside of, if any: second feature = its Neighbor, return VC_CONTINUE;
//   float d = f->Plane.Distance(f1->Head);
//   if (|d| < epsilon) { Distance = 0; first CP = v's position; second CP = f1->Head; return VC_PENETRATION; }
//   for each edge e round v (v->pPlanes[i].Neighbor): the other end transformed (VCTransformedFeature on the stack);
//       if it is nearer the face's plane on the same side: first feature = e, return VC_CONTINUE;
//   if (0 < d) { first CP = v's position; second CP = f1->Head - d * f->Plane's normal; Distance = d; return VC_DISJOINT; }
//   below the face: of the second polyhedron's faces, the one with the largest distance from f1->Head becomes the second feature;
//   Distance = that distance; first CP = v's position; second CP = f1->Head - Distance * its normal;
//   return Distance < 0 ? VC_PENETRATION : VC_DISJOINT;
void VCWitness_CheckVertexFace(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 240;  // a VCTransformedFeature at 0
    c.r[29].d[0] = sext(sp);
    c.r[2].d[0] = 1;
    SD(sp + 192, c.r[30].d[0]), SD(sp + 160, c.r[22].d[0]);
    c.r[30].d[0] = c.r[5].d[0];  // t1
    SD(sp + 64, c.r[16].d[0]), SD(sp + 208, c.r[31].d[0]);
    c.r[16].d[0] = c.r[4].d[0];  // this
    SD(sp + 176, c.r[23].d[0]), SD(sp + 144, c.r[21].d[0]), SD(sp + 128, c.r[20].d[0]), SD(sp + 112, c.r[19].d[0]);
    SD(sp + 96, c.r[18].d[0]), SD(sp + 80, c.r[17].d[0]);
    SW(sp + 232, c.f[21].u), SW(sp + 224, c.f[20].u);
    {
        const u32 self = c.r[16].w[0];
        c.r[3].d[0] = sext(LW(self));
        c.r[22].d[0] = c.r[7].d[0];  // f1
        c.r[19].d[0] = sext(LW(self + (c.r[3].d[0] == 1 ? kWitF1 : kWitF2)));  // v
        c.r[2].d[0] = 2;
        c.r[18].d[0] = sext(LW(self + (c.r[3].d[0] != 2 ? kWitF2 : kWitF1)));  // f
    }
    c.r[4].d[0] = c.r[22].d[0];
    c.r[5].d[0] = c.r[30].d[0];
    c.r[6].d[0] = c.r[19].d[0];
    c.r[31].d[0] = 0x1d10e0;
    F_001d00f8(c);  // f1->TransformVertex(t1, v)

    // the side plane f1->Head is furthest outside of (index in t0, -1 for none)
    c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[18].w[0] + kFeatureNumPlanes);
    c.r[8].d[0] = (u64)-1;
    c.r[3].d[0] = LB(c.r[18].w[0] + kFeatureNumPlanes);
    c.f[3].u = 0;
    c.r[5].d[0] = 0;
    if ((s64)c.r[2].d[0] > 0) {
        c.r[7].d[0] = sext(LW(c.r[18].w[0] + kFacePlanes));
        c.r[6].d[0] = c.r[3].d[0];
        c.vf[3].q = LQ(c.r[22].w[0] + kTFHead);
        c.r[2].d[0] = kVPlaneSize;
        for (;;) {
            c.vf[2].q = c.vf[3].q;
            c.r[3].d[0] = opl_mult(c, c.r[5].w[0], c.r[2].w[0], 0);
            vsub_w0(c, 2);
            c.r[2].d[0] = sext(c.r[3].w[0] + c.r[7].w[0]);
            c.r[2].d[0] = sext(c.r[2].w[0] + kVPlanePlane);
            face_plane_distance(c);
            flt(c, 0, 3);
            c.r[2].d[0] = sext(c.r[6].w[0] << 24);
            if (fc(c)) {
                c.f[3].u = c.f[0].u;
                c.r[8].d[0] = c.r[5].d[0];
            }
            c.r[5].d[0] = sext(c.r[5].w[0] + 1);
            c.r[2].d[0] = sext((u32)((s32)c.r[2].w[0] >> 24));
            const bool more = (s64)c.r[5].d[0] < (s64)c.r[2].d[0];
            c.r[2].d[0] = kVPlaneSize;
            if (!more) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
    }
    {
        const bool none = c.r[8].d[0] == (u64)-1;
        c.r[2].d[0] = kVPlaneSize;
        if (!none) {
            c.r[4].d[0] = sext(LW(c.r[18].w[0] + kFacePlanes));
            c.r[2].d[0] = opl_mult(c, c.r[8].w[0], c.r[2].w[0], 0);
            c.r[5].d[0] = sext(LW(c.r[16].w[0]));
            c.r[3].d[0] = 2;
            c.r[2].d[0] = sext(c.r[2].w[0] + c.r[4].w[0]);
            c.r[2].d[0] = sext(LW(c.r[2].w[0] + kVPlaneNeighbor));
            set_feature(c.r[16].w[0], c.r[5].d[0] == c.r[3].d[0], c.r[2].w[0]);
            c.r[2].d[0] = 0;
            goto out;
        }
    }

    // d = the face's plane at f1->Head (f21, and f20)
    {
        const u32 face = c.r[18].w[0];
        c.f[2].u = LW(face + kFacePlane);
        c.vf[2].q = LQ(c.r[22].w[0] + kTFHead);
        c.f[1].u = LW(face + kFacePlane + 4);
        c.r[23].d[0] = sext(face + kFacePlane);
        c.f[0].u = LW(face + kFacePlane + 8);
        vsub_w0(c, 2);
        c.r[3].d[0] = sext(c.f[1].u);
        c.r[5].d[0] = sext(c.f[2].u);
        c.r[6].d[0] = sext(c.f[0].u);
        c.r[4] = pextlw(c.r[3], c.r[5]);
        c.r[2] = pextlw(kZeroGPR, c.r[6]);
        c.r[3].d[0] = sext(LW(c.r[23].w[0] + kPlaneDistance));
        c.r[2] = pcpyld(c.r[2], c.r[4]);
        c.r[3] = pextlw(c.r[3], c.r[3]);
        c.vf[1].q = c.r[2].q;
        c.r[3] = pextlw(c.r[3], c.r[3]);
        vmul_xyz(c, 2, 1, 2);
        vadd_bc_x(c, 1, 2, 2, 1);
        vadd_bc_x(c, 1, 1, 2, 2);
        c.vf[2].q = c.r[3].q;
        vsub_bc_x(c, 1, 1, 2, 0);
        c.r[2].q = c.vf[1].q;
        c.f[21].u = c.r[2].w[0];
        c.f[20].u = c.f[21].u;
        c.f[1].f = std::fabs(c.f[21].f);
        c.f[0].u = LW(c.r[28].w[0] - 28448);  // epsilon
        flt(c, 1, 0);
        c.r[2].d[0] = sext(c.r[16].w[0] + kWitCP2);
    }
    if (fc(c)) {
        // on the face's plane: penetration, the CPs are v's position and f1->Head
        const u32 self = c.r[16].w[0], v = c.r[19].w[0];
        SW(self + kWitDistance, 0);
        c.r[4].d[0] = sext(LW(self));
        c.r[6].d[0] = sext(self + kWitCP1);
        c.f[0].u = LW(v + kVertexPosition + 8);
        c.r[5].d[0] = c.r[2].d[0];
        c.f[1].u = LW(v + kVertexPosition);
        c.r[3].d[0] = c.r[4].d[0] ^ 1;
        c.f[2].u = LW(v + kVertexPosition + 4);
        if (c.r[3].d[0] == 0) c.r[2].d[0] = c.r[6].d[0];
        SW(c.r[2].w[0] + 8, c.f[0].u);
        c.r[4].d[0] ^= 2;
        SW(c.r[2].w[0] + 0, c.f[1].u);
        if (c.r[4].d[0] == 0) c.r[5].d[0] = c.r[6].d[0];
        SW(c.r[2].w[0] + 4, c.f[2].u);
        c.vf[1].q = LQ(c.r[22].w[0] + kTFHead);
        c.r[2].d[0] = 2;
        SQ(c.r[5].w[0], c.vf[1].q);
        goto out;
    }

    // the edges round v: one whose other end is nearer the plane on the same side is the next feature
    c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[19].w[0] + kFeatureNumPlanes);
    c.r[20].d[0] = 0;
    if ((s64)c.r[2].d[0] > 0) {
        c.r[21].d[0] = 0;
        for (;;) {
            c.r[2].d[0] = sext(LW(c.r[19].w[0] + kVertexPlanes));
            c.r[2].d[0] = sext(c.r[21].w[0] + c.r[2].w[0]);
            c.r[17].d[0] = sext(LW(c.r[2].w[0] + kVPlaneNeighbor));  // e
            c.r[2].d[0] = sext(LW(c.r[17].w[0] + kEdgePlanes));
            c.r[6].d[0] = sext(LW(c.r[2].w[0] + kVPlaneNeighbor));  // one end
            if (c.r[6].d[0] == c.r[19].d[0]) c.r[6].d[0] = sext(LW(c.r[2].w[0] + kVPlaneSize + kVPlaneNeighbor));  // the other
            SW(sp + 0, 0);
            c.r[4].d[0] = c.r[29].d[0];
            c.r[5].d[0] = c.r[30].d[0];
            c.r[31].d[0] = 0x1d12e4;
            F_001d00f8(c);  // the other end, transformed by t1
            {
                const u32 face = c.r[18].w[0];
                c.f[0].u = LW(face + kFacePlane + 8);
                c.vf[2].q = LQ(sp + kTFHead);
                c.f[2].u = LW(face + kFacePlane);
                vsub_w0(c, 2);
                c.f[1].u = LW(face + kFacePlane + 4);
                c.r[3].d[0] = sext(LW(c.r[23].w[0] + kPlaneDistance));
                c.r[7].d[0] = sext(c.f[0].u);
                c.r[3] = pextlw(c.r[3], c.r[3]);
                c.r[5].d[0] = sext(c.f[1].u);
                c.r[2] = pextlw(kZeroGPR, c.r[7]);
                c.r[6].d[0] = sext(c.f[2].u);
                c.r[3] = pextlw(c.r[3], c.r[3]);
                c.r[4] = pextlw(c.r[5], c.r[6]);
                c.f[3].u = 0;
                c.r[2] = pcpyld(c.r[2], c.r[4]);
                c.vf[1].q = c.r[2].q;
                flt(c, 20, 3);
                vmul_xyz(c, 2, 1, 2);
                vadd_bc_x(c, 1, 2, 2, 1);
                vadd_bc_x(c, 1, 1, 2, 2);
                c.vf[2].q = c.r[3].q;
                vsub_bc_x(c, 1, 1, 2, 0);
                c.r[2].q = c.vf[1].q;
                c.f[0].u = c.r[2].w[0];  // the other end's distance
            }
            bool next = false;
            if (fc(c)) {
                flt(c, 20, 0);
                if (fc(c)) {
                    c.r[2].d[0] = sext(LW(c.r[16].w[0]));
                    next = true;
                }
            }
            if (!next) {
                flt(c, 3, 20);
                if (fc(c)) {
                    flt(c, 0, 20);
                    if (fc(c)) {
                        c.r[2].d[0] = sext(LW(c.r[16].w[0]));
                        next = true;
                    }
                }
            }
            if (next) {
                c.r[3].d[0] = 1;
                set_feature(c.r[16].w[0], c.r[2].d[0] == c.r[3].d[0], c.r[17].w[0]);
                c.r[2].d[0] = 0;
                goto out;
            }
            c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[19].w[0] + kFeatureNumPlanes);
            c.r[20].d[0] = sext(c.r[20].w[0] + 1);
            c.r[2].d[0] = (s64)c.r[20].d[0] < (s64)c.r[2].d[0];
            c.r[21].d[0] = sext(c.r[21].w[0] + kVPlaneSize);
            if (c.r[2].d[0] == 0) break;
            if (g_irq_pending) ps2_take_interrupts(c);
        }
    }

    c.f[0].u = 0;
    flt(c, 0, 20);
    c.r[6].d[0] = sext(c.r[16].w[0] + kWitCP1);
    if (fc(c)) {
        // above the face: disjoint, the CPs are v's position and f1->Head - d * the face's normal
        const u32 self = c.r[16].w[0], v = c.r[19].w[0], face = c.r[18].w[0];
        c.r[4].d[0] = sext(LW(self));
        c.f[0].u = LW(v + kVertexPosition + 8);
        c.r[2].d[0] = sext(self + kWitCP2);
        c.f[1].u = LW(v + kVertexPosition);
        c.r[3].d[0] = c.r[4].d[0] ^ 1;
        c.f[2].u = LW(v + kVertexPosition + 4);
        if (c.r[3].d[0] == 0) c.r[2].d[0] = c.r[6].d[0];
        SW(c.r[2].w[0] + 8, c.f[0].u);
        c.r[4].d[0] ^= 2;
        SW(c.r[2].w[0] + 0, c.f[1].u);
        c.r[5].d[0] = sext(self + kWitCP2);
        SW(c.r[2].w[0] + 4, c.f[2].u);
        if (c.r[4].d[0] == 0) c.r[5].d[0] = c.r[6].d[0];
        c.f[3].u = c.f[20].u ^ 0x80000000u;
        c.vf[2].q = LQ(c.r[22].w[0] + kTFHead);
        c.f[1].u = LW(face + kFacePlane + 8);
        vsub_w0(c, 2);
        c.f[2].u = LW(face + kFacePlane);
        c.r[2].d[0] = 1;
        c.f[0].u = LW(face + kFacePlane + 4);
        c.r[6].d[0] = sext(c.f[1].u);
        c.r[7].d[0] = sext(c.f[0].u);
        c.r[4] = pextlw(kZeroGPR, c.r[6]);
        c.r[9].d[0] = sext(c.f[2].u);
        c.r[3] = pextlw(c.r[7], c.r[9]);
        c.r[13] = pcpyld(c.r[4], c.r[3]);
        c.vf[1].q = c.r[13].q;
        c.r[3].d[0] = sext(c.f[3].u);
        set_i(c, c.r[3].w[0]);
        vput(c, 1, 0xe, ee_mul4(vget(c, 1), vf_splat(c.vi_i)));
        vput(c, 2, 0xe, ee_add4(vget(c, 2), vget(c, 1)));
        SQ(c.r[5].w[0], c.vf[2].q);
        SW(self + kWitDistance, c.f[20].u);
        goto out;
    }

    {
        // below the face: the second polyhedron's face nearest outside becomes the second feature
        const u32 self = c.r[16].w[0];
        c.r[11].d[0] = sext(LW(self));
        c.r[2].d[0] = 2;
        c.r[3].d[0] = sext(LW(self + (c.r[11].d[0] != 2 ? kWitP2 : kWitP1)));
        const u32 poly = c.r[3].w[0];
        c.r[2].d[0] = (u64)(s64)(s16)LH(poly + kPolyNumFaces);
        c.r[7].d[0] = c.r[18].d[0];
        c.r[12].d[0] = LH(poly + kPolyNumFaces);
        c.r[6].d[0] = 0;
        if ((s64)c.r[2].d[0] > 0) {
            c.r[8].d[0] = sext(LW(poly + kPolyFaces));
            c.r[10].d[0] = sext(self + kWitCP2);
            c.r[9].d[0] = sext(self + kWitCP1);
            c.r[2].d[0] = kFaceSize;
            for (;;) {
                c.vf[2].q = LQ(c.r[22].w[0] + kTFHead);
                c.r[3].d[0] = opl_mult(c, c.r[6].w[0], c.r[2].w[0], 0);
                vsub_w0(c, 2);
                c.r[5].d[0] = sext(c.r[3].w[0] + c.r[8].w[0]);
                const u32 face = c.r[5].w[0];
                c.f[0].u = LW(face + kFacePlane + 4);
                c.r[4].d[0] = sext(LW(face + kFacePlane + kPlaneDistance));
                c.f[2].u = LW(face + kFacePlane);
                c.r[4] = pextlw(c.r[4], c.r[4]);
                c.r[13].d[0] = sext(c.f[0].u);
                c.r[4] = pextlw(c.r[4], c.r[4]);
                c.f[1].u = LW(face + kFacePlane + 8);
                c.r[2].d[0] = sext(c.f[2].u);
                c.r[3] = pextlw(c.r[13], c.r[2]);
                c.r[13].d[0] = sext(c.f[1].u);
                c.r[2] = pextlw(kZeroGPR, c.r[13]);
                c.r[2] = pcpyld(c.r[2], c.r[3]);
                c.vf[1].q = c.r[2].q;
                vmul_xyz(c, 2, 1, 2);
                vadd_bc_x(c, 1, 2, 2, 1);
                vadd_bc_x(c, 1, 1, 2, 2);
                c.vf[2].q = c.r[4].q;
                vsub_bc_x(c, 1, 1, 2, 0);
                c.r[2].q = c.vf[1].q;
                c.f[0].u = c.r[2].w[0];
                flt(c, 21, 0);
                c.r[2].d[0] = 2;
                if (fc(c)) {
                    c.f[21].u = c.f[0].u;
                    c.r[7].d[0] = c.r[5].d[0];
                    set_feature(c.r[16].w[0], c.r[11].d[0] == c.r[2].d[0], c.r[7].w[0]);
                }
                c.r[2].d[0] = sext(c.r[12].w[0] << 16);
                c.r[6].d[0] = sext(c.r[6].w[0] + 1);
                c.r[2].d[0] = sext((u32)((s32)c.r[2].w[0] >> 16));
                const bool more = (s64)c.r[6].d[0] < (s64)c.r[2].d[0];
                c.r[2].d[0] = kFaceSize;
                if (!more) break;
                if (g_irq_pending) ps2_take_interrupts(c);
            }
        } else {
            c.r[10].d[0] = sext(self + kWitCP2);
            c.r[9].d[0] = sext(self + kWitCP1);
        }
        SW(self + kWitDistance, c.f[21].u);
    }
    {
        const u32 self = c.r[16].w[0], v = c.r[19].w[0];
        c.r[2].d[0] = c.r[11].d[0] ^ 1;
        c.r[4].d[0] = c.r[9].d[0];
        c.r[3].d[0] = sext(LW(self));
        c.f[0].u = LW(v + kVertexPosition + 8);
        if (c.r[2].d[0] != 0) c.r[4].d[0] = c.r[10].d[0];
        c.f[1].u = LW(v + kVertexPosition);
        c.r[2].d[0] = sext(self + kWitCP1);
        c.f[2].u = LW(v + kVertexPosition + 4);
        c.r[3].d[0] ^= 2;
        SW(c.r[4].w[0] + 8, c.f[0].u);
        c.r[5].d[0] = sext(self + kWitCP2);
        SW(c.r[4].w[0] + 0, c.f[1].u);
        if (c.r[3].d[0] == 0) c.r[5].d[0] = c.r[2].d[0];
        SW(c.r[4].w[0] + 4, c.f[2].u);
        c.f[4].u = c.f[21].u ^ 0x80000000u;
        c.f[3].u = 0;
        const u32 face = c.r[7].w[0];
        c.vf[2].q = LQ(c.r[22].w[0] + kTFHead);
        c.f[1].u = LW(face + kFacePlane + 8);
        vsub_w0(c, 2);
        c.f[0].u = LW(face + kFacePlane + 4);
        flt(c, 21, 3);
        c.f[2].u = LW(face + kFacePlane);
        c.r[2].d[0] = 1;
        c.r[3].d[0] = sext(c.f[1].u);
        c.r[4] = pextlw(kZeroGPR, c.r[3]);
        c.r[6].d[0] = sext(c.f[0].u);
        c.r[7].d[0] = sext(c.f[2].u);
        c.r[3] = pextlw(c.r[6], c.r[7]);
        c.r[13].d[0] = sext(c.f[4].u);
        c.r[9] = pcpyld(c.r[4], c.r[3]);
        c.vf[1].q = c.r[9].q;
        set_i(c, c.r[13].w[0]);
        vput(c, 1, 0xe, ee_mul4(vget(c, 1), vf_splat(c.vi_i)));
        vput(c, 2, 0xe, ee_add4(vget(c, 2), vget(c, 1)));
        SQ(c.r[5].w[0], c.vf[2].q);
        if (fc(c)) c.r[2].d[0] = 2;
    }
out:
    c.r[31].d[0] = LD(sp + 208), c.r[30].d[0] = LD(sp + 192), c.r[23].d[0] = LD(sp + 176), c.r[22].d[0] = LD(sp + 160);
    c.r[21].d[0] = LD(sp + 144), c.r[20].d[0] = LD(sp + 128), c.r[19].d[0] = LD(sp + 112), c.r[18].d[0] = LD(sp + 96);
    c.r[17].d[0] = LD(sp + 80), c.r[16].d[0] = LD(sp + 64);
    c.f[21].u = LW(sp + 232), c.f[20].u = LW(sp + 224);
    c.r[29].d[0] = sext(sp + 240);
}


// ---- the particles: AcidEffectSystem (acidfxe.cpp) ----

}  // namespace

void F_00250f38(Ctx &c);  // unsigned int bGetTicker()
void F_00250f48(Ctx &c);  // float bGetTickerDifference(unsigned int, unsigned int)
void F_001286a0(Ctx &c);  // void AcidEffectSystem::UpdateInterestPoints()
void F_00127700(Ctx &c);  // void AcidEffectSystem::TriggerEmitter(AcidEmitter *, float, Car *) (hooked: Particles High)
void F_00126960(Ctx &c);  // void hermite_basis(bMatrix4 *, bMatrix4 *, float, float, float, float)
void F_0012a348(Ctx &c);  // AcidParticle::~AcidParticle() with delete
void F_0012a258(Ctx &c);  // AcidActiveGroup::~AcidActiveGroup() with delete

namespace {

// AcidEffectSystem: ActiveGroupList at 0, AutoEmitterList at 8, UpdateTime at 92. AcidEmitter: State 16, RemainingCycleTime 20,
// EmissionCountdown 24, EmitterData 28, RandomSeed 36. AcidActiveGroup: EmitterData 8, pCar 16, ParticleList 20. AcidParticle: Life 8,
// Speed 12, Inherit 14, X Y Z 16, VX VY VZ 28, Frame 31. AcidEmitterData: ContactSheetW 25, H 26, AnimFPS 27, MotionLive 30, OnCycle 32
// (its variance 36), OffCycle 40 (44), MotionInherit 80, the gravity at 132 and the drag at 136. A camera's interest points
// (gp - 23512): its track 144..156 and 224..252, the hermite bases at 256 and 320 from 160 and a frame on the stack.
const u32 kAcidGroups = 0, kAcidEmitters = 8, kAcidUpdateTime = 92;
const u32 kEmState = 16, kEmRemaining = 20, kEmCountdown = 24, kEmData = 28, kEmSeed = 36;
const u32 kGroupData = 8, kGroupCar = 16, kGroupParticles = 20;
const u32 kPartLife = 8, kPartSpeed = 12, kPartInherit = 14, kPartX = 16, kPartV = 28, kPartFrame = 31;
const u32 kEdSheetW = 25, kEdSheetH = 26, kEdAnimFPS = 27, kEdMotionLive = 30, kEdOnCycle = 32, kEdOffCycle = 40,
          kEdMotionInherit = 80, kEdGravity = 132, kEdDrag = 136;
const u32 kCarVelocity = 112;

void fmul_(Ctx &c, int d, int s, int t) { c.f[d].f = ee_mul(c.f[s].f, c.f[t].f); }
void fsub_(Ctx &c, int d, int s, int t) { c.f[d].f = ee_sub(c.f[s].f, c.f[t].f); }
void cvt_s_w(Ctx &c, int d, u32 bits)
{
    c.f[d].u = bits;
    FPL_cvt_s_w(c, c.f[d], c.f[d], c.f[d]);
}
s64 cvt_w_s(Ctx &c, int d, int s)
{
    FPL_cvt_w_s(c, c.f[d], c.f[s], c.f[s]);
    return (s64)(s32)c.f[d].u;
}
void flt_(Ctx &c, int s, int t) { c.fcr31 = fcl_lt(c.fcr31, c.f[s].f, c.f[t].f); }
void fle_(Ctx &c, int s, int t) { c.fcr31 = fcl_le(c.fcr31, c.f[s].f, c.f[t].f); }
void feq_(Ctx &c, int s, int t) { c.fcr31 = fcl_eq(c.fcr31, c.f[s].f, c.f[t].f); }
bool fc_(const Ctx &c) { return (c.fcr31 & FCR31_C) != 0; }
// LUI at, hi; MTC1 at, f: a float constant through $at
void lui_f(Ctx &c, int f, u32 bits)
{
    c.r[1].d[0] = sext(bits);
    c.f[f].u = bits;
}

// void AcidEffectSystem::DoTimeStep(float t), 0x128718
//   unsigned int start = bGetTicker(); int ticks = bFloatToInt(t * 1024); UpdateInterestPoints();
//   every auto emitter: State 1 (on) emits (TriggerEmitter(e, t, 0)); a state past 1 stops the walk after it; while its cycle runs
//   (RemainingCycleTime not 0) it counts down by t, and at its end turns over: on -> off (OffCycle) or off -> on (OnCycle), the
//   new time cycle + variance * cycle * bRandom (xorshift on RandomSeed) plus the overrun, EmissionCountdown 0
//   in a race (the game flow 3) the cameras' interest points: hermite_basis twice from the camera's track
//   every active group: its frame count (2^(W+H) frames, 1/AnimFPS s each in ticks), drag and gravity, the car's motion * t when
//   MotionLive; each particle loses ticks of Life (gone at 0), moves frame on, its velocity (direction * speed / 128 * 127 scale) takes
//   drag (against it, by v^2) and gravity down, position += velocity * t (+ inherited motion), then speed and direction (127ths) again; an empty
//   group goes
//   UpdateTime = bGetTickerDifference(start, bGetTicker());
void AcidEffectSystem_DoTimeStep(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 304;  // the interest points' frame at 0..63, start at 64
    c.r[29].d[0] = sext(sp);
    SD(sp + 160, c.r[21].d[0]);
    SW(sp + 272, c.f[24].u);
    c.r[21].d[0] = c.r[4].d[0];  // s5 = this
    SD(sp + 208, c.r[30].d[0]);
    c.f[24].u = c.f[12].u;  // t
    SD(sp + 144, c.r[20].d[0]), SD(sp + 128, c.r[19].d[0]);
    c.r[20].d[0] = 0;
    SD(sp + 80, c.r[16].d[0]);
    c.r[19].d[0] = sext(c.r[21].w[0] + kAcidEmitters);  // s3 = the emitters' list
    SD(sp + 224, c.r[31].d[0]), SD(sp + 192, c.r[23].d[0]), SD(sp + 176, c.r[22].d[0]), SD(sp + 112, c.r[18].d[0]);
    SD(sp + 96, c.r[17].d[0]);
    SW(sp + 296, c.f[27].u), SW(sp + 288, c.f[26].u), SW(sp + 280, c.f[25].u), SW(sp + 264, c.f[23].u), SW(sp + 256, c.f[22].u);
    SW(sp + 248, c.f[21].u), SW(sp + 240, c.f[20].u);
    c.r[31].d[0] = 0x128778;
    F_00250f38(c);  // start = bGetTicker()
    lui_f(c, 0, 0x44800000);  // 1024
    c.r[4].d[0] = c.r[21].d[0];
    SW(sp + 64, c.r[2].w[0]);
    fmul_(c, 0, 24, 0);
    c.r[30].d[0] = cvt_w_s(c, 1, 0);  // s8 = ticks
    c.r[31].d[0] = 0x1287a0;
    F_001286a0(c);  // UpdateInterestPoints()

    // the auto emitters
    c.r[16].d[0] = sext(LW(c.r[21].w[0] + kAcidEmitters));
    const bool no_emitters = c.r[16].d[0] == c.r[19].d[0];
    c.r[2].d[0] = sext(LW(c.r[28].w[0] - 21420));  // the game flow's state
    if (!no_emitters) {
        c.f[21].u = 0;
        c.r[22].d[0] = 1;
        lui_f(c, 20, 0x30000000);  // 2^-31
        c.r[18].d[0] = sext(LW(c.r[16].w[0]));  // next
        for (;;) {
            const u32 e = c.r[16].w[0];
            c.r[17].d[0] = sext(LW(e + kEmState));
            if (c.r[17].d[0] != c.r[22].d[0]) {
                if (c.r[17].d[0] != 0) c.r[20].d[0] = c.r[22].d[0];
            } else {
                c.r[4].d[0] = c.r[21].d[0];
                c.r[5].d[0] = c.r[16].d[0];
                c.f[12].u = c.f[24].u;
                c.r[6].d[0] = 0;
                c.r[31].d[0] = 0x1287e4;
                F_00127700(c);  // TriggerEmitter(e, t, 0)
            }
            const u32 em = c.r[16].w[0];
            c.f[3].u = LW(em + kEmRemaining);
            c.f[0].u = 0;
            feq_(c, 3, 0);
            const bool idle = fc_(c);
            c.r[2].d[0] = c.r[17].d[0] < 2;  // SLTIU
            if (!idle && c.r[2].d[0] != 0) {
                fsub_(c, 3, 3, 24);
                fle_(c, 3, 0);
                if (!fc_(c)) {
                    SW(em + kEmRemaining, c.f[3].u);
                } else {
                    // the cycle turns over
                    c.r[2].d[0] = sext(LW(em + kEmData));
                    const u32 ed = c.r[2].w[0];
                    if (c.r[17].d[0] != 0) {
                        c.f[2].u = LW(ed + kEdOffCycle + 4);
                        c.r[17].d[0] = 0;
                        c.f[1].u = LW(ed + kEdOffCycle);
                    } else {
                        c.f[2].u = LW(ed + kEdOnCycle + 4);
                        c.r[17].d[0] = 1;
                        c.f[1].u = LW(ed + kEdOnCycle);
                    }
                    feq_(c, 1, 21);
                    if (!fc_(c)) {
                        // cycle + variance * cycle * bRandom: xorshift, the seed's low 31 bits over 2^31
                        c.r[2].d[0] = sext(LW(em + kEmSeed));
                        fmul_(c, 2, 2, 1);
                        c.r[3].d[0] = sext(c.r[2].w[0] << 17);
                        c.r[2].d[0] ^= c.r[3].d[0];
                        c.r[3].d[0] = sext(c.r[2].w[0] >> 13);
                        c.r[2].d[0] ^= c.r[3].d[0];
                        c.r[4].d[0] = sext(c.r[2].w[0] << 5);
                        c.r[2].d[0] ^= c.r[4].d[0];
                        c.r[3].d[0] = sext(c.r[2].w[0] << 1);
                        SW(em + kEmSeed, c.r[2].w[0]);
                        c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
                        fsub_(c, 1, 1, 2);
                        if ((s64)c.r[2].d[0] >= 0) {
                            cvt_s_w(c, 0, c.r[2].w[0]);
                        } else {
                            c.r[2].d[0] &= 1;
                            c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
                            c.r[2].d[0] |= c.r[3].d[0];
                            cvt_s_w(c, 0, c.r[2].w[0]);
                            c.f[0].f = ee_add(c.f[0].f, c.f[0].f);
                        }
                        fmul_(c, 0, 0, 20);
                        fmul_(c, 0, 0, 2);
                        c.f[1].f = ee_add(c.f[1].f, c.f[0].f);
                        c.f[1].f = ee_add(c.f[1].f, c.f[3].f);
                    }
                    SW(em + kEmState, c.r[17].w[0]);
                    SW(em + kEmRemaining, c.f[1].u);
                    SW(em + kEmCountdown, 0);
                }
            }
            const bool stop = c.r[20].d[0] != 0;
            c.r[16].d[0] = c.r[18].d[0];
            if (stop || c.r[18].d[0] == c.r[19].d[0]) break;
            c.r[18].d[0] = sext(LW(c.r[16].w[0]));
            if (g_irq_pending) ps2_take_interrupts(c);
        }
        c.r[2].d[0] = sext(LW(c.r[28].w[0] - 21420));
    }

    c.r[2].d[0] ^= 3;
    bool groups = true;
    if (c.r[2].d[0] != 0) {
        c.r[17].d[0] = sext(LW(c.r[21].w[0] + kAcidGroups));
    } else {
        // in a race: the cameras' interest points
        c.r[16].d[0] = sext(LW(c.r[28].w[0] - 23512));
        c.r[17].d[0] = sext(c.r[28].w[0] - 23512);
        if (c.r[16].d[0] == c.r[17].d[0]) {
            c.r[17].d[0] = sext(LW(c.r[21].w[0] + kAcidGroups));
        } else {
            c.f[26].u = LW(c.r[28].w[0] - 32096);
            c.f[25].u = LW(c.r[28].w[0] - 32092);
            c.f[0].u = LW(c.r[16].w[0] + 224);
            for (;;) {
                const u32 cam = c.r[16].w[0];
                c.r[4].d[0] = sext(cam + 256);
                c.f[23].u = LW(cam + 144);
                c.r[5].d[0] = sext(cam + 160);
                c.f[21].u = LW(cam + 148);
                c.f[22].u = LW(cam + 152);
                fmul_(c, 23, 23, 26);
                c.f[20].u = LW(cam + 156);
                fmul_(c, 21, 21, 26);
                SW(sp + 0, c.f[0].u);
                fmul_(c, 22, 22, 26);
                fmul_(c, 20, 20, 26);
                c.f[12].u = c.f[23].u;
                c.f[0].u = LW(cam + 228);
                c.f[13].u = c.f[21].u;
                c.f[14].u = c.f[22].u;
                SW(sp + 16, c.f[0].u);
                c.f[15].u = c.f[20].u;
                c.f[0].u = LW(cam + 232);
                SW(sp + 32, c.f[0].u);
                c.f[1].u = LW(cam + 236);
                SW(sp + 48, c.f[1].u);
                c.f[0].u = LW(cam + 240);
                fmul_(c, 0, 0, 25);
                SW(sp + 4, c.f[0].u);
                c.f[1].u = LW(cam + 244);
                fmul_(c, 1, 1, 25);
                SW(sp + 20, c.f[1].u);
                c.f[0].u = LW(cam + 248);
                fmul_(c, 0, 0, 25);
                SW(sp + 36, c.f[0].u);
                c.f[1].u = LW(cam + 252);
                fmul_(c, 1, 1, 25);
                SW(sp + 52, c.f[1].u);
                c.r[31].d[0] = 0x1289a0;
                F_00126960(c);  // hermite_basis(cam + 256, cam + 160, ...)
                c.r[4].d[0] = sext(c.r[16].w[0] + 320);
                c.f[12].u = c.f[23].u, c.f[13].u = c.f[21].u, c.f[14].u = c.f[22].u, c.f[15].u = c.f[20].u;
                c.r[5].d[0] = c.r[29].d[0];
                c.r[31].d[0] = 0x1289bc;
                F_00126960(c);  // hermite_basis(cam + 320, the frame, ...)
                c.r[16].d[0] = sext(LW(c.r[16].w[0]));
                if (c.r[16].d[0] == c.r[17].d[0]) break;
                c.f[0].u = LW(c.r[16].w[0] + 224);
                if (g_irq_pending) ps2_take_interrupts(c);
            }
            c.r[17].d[0] = sext(LW(c.r[21].w[0] + kAcidGroups));
        }
    }

    // the active groups
    if (c.r[17].d[0] == c.r[21].d[0]) groups = false;
    if (groups) {
        lui_f(c, 27, 0x3f800000);  // 1
        c.r[22].d[0] = sext(LW(c.r[17].w[0]));  // next group
        for (;;) {
            const u32 g = c.r[17].w[0];
            c.r[18].d[0] = sext(LW(g + kGroupData));
            const u32 ed = c.r[18].w[0];
            c.r[2].d[0] = 1;
            c.r[20].d[0] = sext(g + kGroupParticles);  // s4 = the particles' list
            c.r[3].d[0] = (u64)(s64)(s8)LB(ed + kEdSheetW);
            c.r[4].d[0] = (u64)(s64)(s8)LB(ed + kEdSheetH);
            c.r[2].d[0] = sext(c.r[2].w[0] << (c.r[3].w[0] & 31));
            c.r[5].d[0] = (u64)(s64)(s8)LB(ed + kEdAnimFPS);
            c.r[2].d[0] = sext(c.r[2].w[0] << (c.r[4].w[0] & 31));
            c.r[23].d[0] = sext(c.r[2].w[0] - 1);  // s7 = frames - 1
            if (c.r[5].d[0] == 0) {
                c.r[16].d[0] = 0;
            } else {
                cvt_s_w(c, 0, c.r[5].w[0]);
                lui_f(c, 1, 0x44800000);
                c.f[0].f = ee_div(c.f[27].f, c.f[0].f);
                fmul_(c, 0, 0, 1);
                c.r[16].d[0] = cvt_w_s(c, 2, 0);  // s0 = ticks a frame
            }
            c.f[22].u = 0;
            c.f[0].u = LW(ed + kEdGravity);
            c.r[2].d[0] = (u64)(s64)(s8)LB(ed + kEdMotionLive);
            c.f[26].u = c.f[22].u;
            c.f[25].u = c.f[0].u ^ 0x80000000u;  // -gravity
            c.f[20].u = LW(ed + kEdDrag);
            c.f[23].u = c.f[22].u;
            bool load_list = true;
            if (c.r[2].d[0] != 0) {
                c.r[3].d[0] = sext(LW(g + kGroupCar));
                if (c.r[3].d[0] == 0) {
                    c.r[2].d[0] = sext(LW(g + kGroupParticles));
                    load_list = false;
                } else {
                    c.f[0].u = LW(ed + kEdMotionInherit);
                    flt_(c, 23, 0);
                    c.r[2].d[0] = sext(c.r[3].w[0] + kCarVelocity);
                    if (fc_(c)) {
                        // the car's motion this step
                        const u32 v = c.r[2].w[0];
                        c.f[0].u = LW(c.r[3].w[0] + kCarVelocity);
                        c.f[1].u = LW(v + 8);
                        c.f[2].u = LW(v + 4);
                        fmul_(c, 26, 24, 0);
                        fmul_(c, 23, 24, 1);
                        fmul_(c, 22, 24, 2);
                    }
                }
            }
            if (load_list) c.r[2].d[0] = sext(LW(g + kGroupParticles));
            c.r[5].d[0] = c.r[2].d[0];
            if (c.r[2].d[0] != c.r[20].d[0]) {
                lui_f(c, 21, 0x42fe0000);  // 127
                c.r[19].d[0] = sext(LW(c.r[5].w[0]));  // next particle
                for (;;) {
                    const u32 p = c.r[5].w[0];
                    c.r[2].d[0] = (u64)(s64)(s16)LH(p + kPartLife);
                    c.r[6].d[0] = sext(c.r[2].w[0] - c.r[30].w[0]);  // Life - ticks
                    if ((s64)c.r[6].d[0] <= 0) {
                        // gone: out of the list and deleted
                        c.r[2].d[0] = sext(LW(p + 4));
                        c.r[4].d[0] = c.r[5].d[0];
                        c.r[5].d[0] = 3;
                        SW(c.r[2].w[0], c.r[19].w[0]);
                        SW(c.r[19].w[0] + 4, c.r[2].w[0]);
                        c.r[31].d[0] = 0x128cf8;
                        F_0012a348(c);  // delete the particle
                    } else {
                        c.r[7].d[0] = LB(p + kPartFrame);
                        if (c.r[16].d[0] != 0) {
                            // the frame moves on by the ticks: Frame + Life / s0 - (Life - ticks) / s0, wrapped
                            opl_div(c, c.r[2].w[0], c.r[16].w[0], 0);
                            opl_div(c, c.r[6].w[0], c.r[16].w[0], 1);
                            c.r[2].d[0] = c.lo;
                            c.r[3].d[0] = c.lo1;
                            c.r[2].d[0] = sext(c.r[7].w[0] + c.r[2].w[0]);
                            c.r[2].d[0] = sext(c.r[2].w[0] - c.r[3].w[0]);
                            c.r[7].d[0] = c.r[2].d[0] & c.r[23].d[0];
                        }
                        c.r[2].d[0] = LH(p + kPartSpeed);
                        lui_f(c, 2, 0x3c000000);  // 1/128
                        cvt_s_w(c, 1, c.r[2].w[0]);
                        c.r[3].d[0] = (u64)(s64)(s8)LB(p + kPartV);
                        c.f[0].u = LW(c.r[28].w[0] - 32088);  // the 127ths' scale
                        cvt_s_w(c, 5, c.r[3].w[0]);
                        c.r[2].d[0] = LB(p + kPartInherit);
                        fmul_(c, 1, 1, 2);
                        c.r[3].d[0] = (u64)(s64)(s8)LB(p + kPartV + 1);
                        c.r[4].d[0] = (u64)(s64)(s8)LB(p + kPartV + 2);
                        cvt_s_w(c, 3, c.r[2].w[0]);
                        c.f[12].u = 0;
                        fmul_(c, 0, 1, 0);
                        c.f[2].u = LW(c.r[28].w[0] - 32084);  // the inherit's scale
                        cvt_s_w(c, 4, c.r[3].w[0]);
                        c.f[8].u = LW(p + kPartX);
                        cvt_s_w(c, 1, c.r[4].w[0]);
                        c.f[9].u = LW(p + kPartX + 4);
                        fmul_(c, 5, 5, 0);  // vx
                        c.f[10].u = LW(p + kPartX + 8);
                        fmul_(c, 11, 3, 2);  // inherit
                        lui_f(c, 13, 0xbf800000);
                        fmul_(c, 6, 1, 0);  // vz
                        flt_(c, 5, 12);
                        fmul_(c, 7, 4, 0);  // vy
                        if (fc_(c)) lui_f(c, 13, 0x3f800000);
                        flt_(c, 7, 12);
                        lui_f(c, 2, 0xbf800000);
                        if (fc_(c)) lui_f(c, 2, 0x3f800000);
                        flt_(c, 6, 12);
                        lui_f(c, 0, 0xbf800000);
                        fmul_(c, 3, 6, 20);
                        if (fc_(c)) lui_f(c, 0, 0x3f800000);
                        // drag against the motion (sign * drag * v^2), gravity on z, then position += v * t
                        c.r[2].d[0] = (u64)(s64)(s8)LB(c.r[18].w[0] + kEdMotionLive);
                        fmul_(c, 0, 0, 6);
                        fmul_(c, 4, 5, 5);
                        fmul_(c, 1, 13, 20);
                        fmul_(c, 0, 0, 3);
                        fmul_(c, 3, 7, 7);
                        fmul_(c, 2, 2, 20);
                        c.f[0].f = ee_add(c.f[25].f, c.f[0].f);
                        fmul_(c, 1, 1, 4);
                        fmul_(c, 2, 2, 3);
                        fmul_(c, 0, 0, 24);
                        fmul_(c, 1, 1, 24);
                        fmul_(c, 2, 2, 24);
                        c.f[6].f = ee_add(c.f[6].f, c.f[0].f);
                        c.f[5].f = ee_add(c.f[5].f, c.f[1].f);
                        c.f[7].f = ee_add(c.f[7].f, c.f[2].f);
                        fmul_(c, 0, 6, 24);
                        fmul_(c, 1, 5, 24);
                        fmul_(c, 2, 7, 24);
                        c.f[10].f = ee_add(c.f[10].f, c.f[0].f);
                        c.f[8].f = ee_add(c.f[8].f, c.f[1].f);
                        c.f[9].f = ee_add(c.f[9].f, c.f[2].f);
                        if (c.r[2].d[0] != 0) {
                            fmul_(c, 0, 23, 11);
                            fmul_(c, 1, 26, 11);
                            fmul_(c, 2, 22, 11);
                            c.f[10].f = ee_add(c.f[10].f, c.f[0].f);
                            c.f[8].f = ee_add(c.f[8].f, c.f[1].f);
                            c.f[9].f = ee_add(c.f[9].f, c.f[2].f);
                        }
                        // speed (128ths) and direction (127ths) from the new velocity
                        fmul_(c, 0, 5, 5);
                        fmul_(c, 1, 7, 7);
                        fmul_(c, 2, 6, 6);
                        c.f[0].f = ee_add(c.f[0].f, c.f[1].f);
                        c.f[0].f = ee_add(c.f[0].f, c.f[2].f);
                        c.f[1].f = ee_sqrt(c.f[0].f);
                        c.f[2].f = ee_div(c.f[27].f, c.f[1].f);
                        lui_f(c, 0, 0x43000000);  // 128
                        SB(p + kPartFrame, (u8)c.r[7].w[0]);
                        fmul_(c, 0, 1, 0);
                        SH(p + kPartLife, (u16)c.r[6].w[0]);
                        c.r[2].d[0] = cvt_w_s(c, 1, 0);
                        SW(p + kPartX, c.f[8].u);
                        SH(p + kPartSpeed, (u16)c.r[2].w[0]);
                        SW(p + kPartX + 4, c.f[9].u);
                        fmul_(c, 6, 6, 2);
                        SW(p + kPartX + 8, c.f[10].u);
                        fmul_(c, 7, 7, 2);
                        fmul_(c, 5, 5, 2);
                        fmul_(c, 0, 6, 21);
                        c.r[4].d[0] = cvt_w_s(c, 3, 0);
                        fmul_(c, 1, 7, 21);
                        fmul_(c, 2, 5, 21);
                        c.r[3].d[0] = cvt_w_s(c, 3, 1);
                        c.r[2].d[0] = cvt_w_s(c, 0, 2);
                        SB(p + kPartV + 1, (u8)c.r[3].w[0]);
                        SB(p + kPartV, (u8)c.r[2].w[0]);
                        SB(p + kPartV + 2, (u8)c.r[4].w[0]);
                    }
                    c.r[5].d[0] = c.r[19].d[0];
                    if (c.r[5].d[0] == c.r[20].d[0]) break;
                    c.r[19].d[0] = sext(LW(c.r[5].w[0]));
                    if (g_irq_pending) ps2_take_interrupts(c);
                }
                c.r[2].d[0] = sext(LW(c.r[17].w[0] + kGroupParticles));
            }
            if (c.r[2].d[0] == c.r[20].d[0]) {
                // an empty group: out of the list and deleted
                const u32 eg = c.r[17].w[0];
                c.r[3].d[0] = sext(LW(eg));
                c.r[4].d[0] = c.r[17].d[0];
                c.r[2].d[0] = sext(LW(eg + 4));
                c.r[5].d[0] = 3;
                SW(c.r[2].w[0], c.r[3].w[0]);
                SW(c.r[3].w[0] + 4, c.r[2].w[0]);
                c.r[31].d[0] = 0x128d2c;
                F_0012a258(c);  // delete the group
            }
            c.r[17].d[0] = c.r[22].d[0];
            if (c.r[17].d[0] == c.r[21].d[0]) break;
            c.r[22].d[0] = sext(LW(c.r[17].w[0]));
            if (g_irq_pending) ps2_take_interrupts(c);
        }
    }

    c.r[31].d[0] = 0x128d40;
    F_00250f38(c);  // bGetTicker()
    c.r[4].d[0] = sext(LW(sp + 64));
    c.r[5].d[0] = c.r[2].d[0];
    c.r[31].d[0] = 0x128d4c;
    F_00250f48(c);  // bGetTickerDifference(start, now)
    SW(c.r[21].w[0] + kAcidUpdateTime, c.f[0].u);
    c.r[31].d[0] = LD(sp + 224), c.r[30].d[0] = LD(sp + 208), c.r[23].d[0] = LD(sp + 192), c.r[22].d[0] = LD(sp + 176);
    c.r[21].d[0] = LD(sp + 160), c.r[20].d[0] = LD(sp + 144), c.r[19].d[0] = LD(sp + 128), c.r[18].d[0] = LD(sp + 112);
    c.r[17].d[0] = LD(sp + 96), c.r[16].d[0] = LD(sp + 80);
    c.f[27].u = LW(sp + 296), c.f[26].u = LW(sp + 288), c.f[25].u = LW(sp + 280), c.f[24].u = LW(sp + 272);
    c.f[23].u = LW(sp + 264), c.f[22].u = LW(sp + 256), c.f[21].u = LW(sp + 248), c.f[20].u = LW(sp + 240);
    c.r[29].d[0] = sext(sp + 304);
}

// ---- the particles' sprites: AcidEffectSystem::RenderEffects (acidfxe.cpp) ----

}  // namespace

void F_00104448(Ctx &c);  // float CalculateH(unsigned short fov)
void F_0011b3b8(Ctx &c);  // int eGetClipFlags(bVector4 *, bMatrix4 *) (hooked)
void F_0011b2c0(Ctx &c);  // void eMulVector(bVector4 *, const bMatrix4 *, const bVector4 *) (hooked)
void F_0011b350(Ctx &c);  // void eRotTransPers(bVector4 *, bMatrix4 *, bVector4 *) (hooked)
void F_00126af8(Ctx &c);  // void hermite_parameter(bVector4 *, bMatrix4 *, float)
void F_0011b6e0(Ctx &c);  // float eSin(float)
void F_00110378(Ctx &c);  // void eAttachDirectData(TextureInfo *, float, void *, unsigned short)

namespace {

// a VU0 macro instruction's operands as ps2.h's VU_ operations read them: the dest mask (x 8, y 4, z 2, w 1), ft, fs, fd and the
// broadcast lane (x 0 .. w 3); the opcode's own bits are not read there
constexpr u32 vop(u32 dest, u32 ft, u32 fs, u32 fd, u32 bc = 0) { return dest << 21 | ft << 16 | fs << 11 | fd << 6 | bc; }

// void AcidEffectSystem::RenderEffects(eView *view), 0x128da0. Offsets: the system's filter group +64 (on when the byte +77 is set),
// its sprites' count +84 and time +88; the view's number +0, camera +56, matrices +68 (to the view), +72 (the clip test) and +76 (to
// the screen); the camera's field of view +132, car +444 and "inside" +448; a car's views +1300 (a bit for each view's number); a
// group's filter number +12; the emitter data's texture +20, life +56, drawing rule +88, far limit +128, largest size +140 (0: 512),
// colour curve +256 and size curve +320; a particle's angle +10. The frame: the curves at 32 and 96, the particle at 160, its
// screen place at 176, its place in the view at 192, size and angle at 208, colour at 224; the saved state from 288 (this, view,
// start, camera, its car, the three matrices, the filter, the count, the z shift, 255s and zeros at 336 and 352, the next group,
// texture, the sheet's width and masks, the packet's start and end, the list, the group's count, the next particle).
//   start = bGetTicker(); the first view (number 1) begins the frame: count and time 0
//   H = CalculateH(fov) for the sizes; for every active group of a car this view shows (or of none), by its drawing rule (+88 - 1 by
//   the game's table at 0x2ad3b0: 10 not in view 3 nor the camera's own car's; 9, 11, 26 the camera's own car's only in view 3;
//   1, 5, 6 the camera's own car's only when it is not inside), with a texture and the filter's number when one is set:
//   - the curves, the sheet's frames (2^W by 2^H), the packet from the frame's memory (gp - 19388 .. gp - 19384)
//   - every particle while 33 words fit: age = 1 - life / 1024 / data life; out if eGetClipFlags; its place in the view and on
//     the screen; size = hermite_parameter(size curve, age) * H / z, at most the largest; a sprite when over 1 and nearer than the
//     far limit: its corners round the screen place by size (x 8, y 7), turned by the curve's angle +/- its own (+10, odd: back)
//     through the VU0 with eSin when not 0, its colour from the colour curve clamped to 0..255, its frame's u v from the sheet:
//     21 words (84, 0, colour, 1.0, then u v xy z for each corner)
//   - the packet's GIF tag, the overflow noted (gp - 19372, gp - 19368) and eAttachDirectData(texture, the average z, packet)
//   count += the sprites, time += bGetTickerDifference(start, bGetTicker())
void AcidEffectSystem_RenderEffects(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 704;
    c.r[29].d[0] = sext(sp); 
    SW(sp + 292, c.r[5].w[0]);
    SD(sp + 592, c.r[31].d[0]);
    SD(sp + 576, c.r[30].d[0]);
    SD(sp + 560, c.r[23].d[0]);
    SD(sp + 544, c.r[22].d[0]);
    SD(sp + 528, c.r[21].d[0]);
    SD(sp + 512, c.r[20].d[0]);
    SD(sp + 496, c.r[19].d[0]);
    SD(sp + 480, c.r[18].d[0]);
    SD(sp + 464, c.r[17].d[0]);
    SD(sp + 448, c.r[16].d[0]);
    SW(sp + 696, c.f[31].u);
    SW(sp + 688, c.f[30].u);
    SW(sp + 680, c.f[29].u);
    SW(sp + 672, c.f[28].u);
    SW(sp + 664, c.f[27].u);
    SW(sp + 656, c.f[26].u);
    SW(sp + 648, c.f[25].u);
    SW(sp + 640, c.f[24].u);
    SW(sp + 632, c.f[23].u);
    SW(sp + 624, c.f[22].u);
    SW(sp + 616, c.f[21].u);
    SW(sp + 608, c.f[20].u);
    SW(sp + 288, c.r[4].w[0]);
    c.r[31].d[0] = 0x128e08;
    F_00250f38(c); 
    SW(sp + 296, c.r[2].w[0]);
    c.r[2].d[0] = sext(LW(sp + 292));
    c.r[3].d[0] = sext(LW(c.r[2].w[0] + 0));
    c.r[2].d[0] = 1;
    { bool k = c.r[3].d[0] != c.r[2].d[0];
    c.r[4].d[0] = sext(LW(sp + 288));
    if (k) {
    goto first_group;
    }
    }
    c.r[3].d[0] = sext(LW(sp + 288));
    SW(c.r[3].w[0] + 88, 0);
    SW(c.r[3].w[0] + 84, 0);
first_group:;
    c.r[2].d[0] = sext(LW(c.r[4].w[0] + 0));
    { bool k = c.r[2].d[0] == c.r[4].d[0];
    c.r[5].d[0] = sext(LW(sp + 292));
    if (k) {
    goto epilogue;
    }
    }
    c.r[6].d[0] = sext(LW(sp + 292));
    c.r[5].d[0] = sext(LW(c.r[5].w[0] + 68));
    SW(sp + 320, 0);
    SW(sp + 308, c.r[5].w[0]);
    c.r[8].d[0] = sext(LW(sp + 292));
    c.r[6].d[0] = sext(LW(c.r[6].w[0] + 56));
    c.r[11].d[0] = sext(LW(sp + 292));
    SW(sp + 300, c.r[6].w[0]);
    lui_f(c, 31, 0x3f800000);
    c.f[0].u = LW(c.r[5].w[0] + 0);
    c.r[7].d[0] = sext(LW(c.r[6].w[0] + 444));
    SW(sp + 0, c.f[0].u);
    SW(sp + 304, c.r[7].w[0]);
    lui_f(c, 30, 0x3f600000);
    c.f[0].u = LW(c.r[5].w[0] + 16);
    c.r[8].d[0] = sext(LW(c.r[8].w[0] + 72));
    c.r[4].d[0] = LH(c.r[6].w[0] + 132);
    SW(sp + 312, c.r[8].w[0]);
    SW(sp + 4, c.f[0].u);
    c.r[11].d[0] = sext(LW(c.r[11].w[0] + 76));
    SW(sp + 316, c.r[11].w[0]);
    c.f[0].u = LW(c.r[5].w[0] + 32);
    SW(sp + 12, 0);
    SW(sp + 8, c.f[0].u);
    c.f[1].u = LW(c.r[5].w[0] + 4);
    SW(sp + 16, c.f[1].u);
    c.f[0].u = LW(c.r[5].w[0] + 20);
    SW(sp + 20, c.f[0].u);
    c.f[1].u = LW(c.r[5].w[0] + 36);
    SW(sp + 28, 0);
    SW(sp + 24, c.f[1].u);
    c.r[31].d[0] = 0x128ec0;
    F_00104448(c); 
    c.r[3].d[0] = sext(LW(sp + 288));
    c.r[2].d[0] = (u64)((s64)(s8)LB(c.r[3].w[0] + 77));
    { bool k = c.r[2].d[0] == 0;
    c.f[29].u = c.f[0].u;
    if (k) {
    goto filter_done;
    }
    }
    c.r[4].d[0] = sext(LW(c.r[3].w[0] + 64));
    SW(sp + 320, c.r[4].w[0]);
filter_done:;
    c.r[3].d[0] = sext(0x437f0000u);
    c.r[4].d[0] = 0;
    MMI_pextlw(c, 2, 3, 3, 18);
    MMI_pextlw(c, 5, 3, 3, 18);
    MMI_pcpyld(c, 7, 5, 2, 14);
    MMI_pextlw(c, 6, 4, 4, 18);
    MMI_pextlw(c, 3, 4, 4, 18);
    SW(sp + 324, 0);
    MMI_pcpyld(c, 8, 6, 3, 14);
    SQ(sp + 336, c.r[7].q);
    c.r[11].d[0] = sext(LW(sp + 288));
    SQ(sp + 352, c.r[8].q);
    c.r[2].d[0] = sext(LW(c.r[28].w[0] - 23440));
    c.r[8].d[0] = sext(LW(c.r[11].w[0] + 0));
    { bool k = c.r[8].d[0] == c.r[11].d[0];
    SW(sp + 328, c.r[2].w[0]);
    if (k) {
    goto finish;
    }
    }
    c.r[3].d[0] = sext(LW(c.r[8].w[0] + 0));
group:;
    c.r[5].d[0] = sext(LW(c.r[8].w[0] + 16));
    { bool k = c.r[5].d[0] == 0;
    SW(sp + 368, c.r[3].w[0]);
    if (k) {
    goto no_car;
    }
    }
    c.r[4].d[0] = sext(LW(sp + 292));
    c.r[2].d[0] = sext(LW(c.r[5].w[0] + 1300));
    c.r[7].d[0] = sext(LW(c.r[4].w[0] + 0));
    c.r[2].d[0] = sext((s32)c.r[2].w[0] >> (c.r[7].w[0] & 31));
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    if (c.r[2].d[0] == 0) {
    c.r[8].d[0] = sext(LW(sp + 368));
    goto next_group;
    }
    c.r[6].d[0] = sext(LW(c.r[8].w[0] + 8));
    c.r[2].d[0] = sext(LW(c.r[6].w[0] + 88));
    c.r[4].d[0] = sext(c.r[2].w[0] - 1);
    c.r[3].d[0] = (u64)(c.r[4].d[0] < (u64)(s64)26);
    { bool k = c.r[3].d[0] == 0;
    c.r[2].d[0] = sext(0x2b0000u);
    if (k) {
    goto texture;
    }
    }
    c.r[3].d[0] = sext(c.r[4].w[0] << 2);
    c.r[2].d[0] = sext(c.r[2].w[0] - 11344);
    c.r[3].d[0] = sext(c.r[3].w[0] + c.r[2].w[0]);
    c.r[4].d[0] = sext(LW(c.r[3].w[0] + 0));
    { u32 t = c.r[4].w[0];
    switch (t) { case 0x128f78: goto rule_a; case 0x128f94: goto rule_b; case 0x128fb0: goto rule_c; case 0x128fd8: goto texture; case 0x129100: goto no_sprites; default: ps2_call(c, t); return; }
    }
rule_a:;
    c.r[2].d[0] = 3;
    { bool k = c.r[7].d[0] == c.r[2].d[0];
    c.r[7].d[0] = sext(LW(sp + 304));
    if (k) {
    goto skip_group;
    }
    }
    if (c.r[7].d[0] == c.r[5].d[0]) {
    c.r[8].d[0] = sext(LW(sp + 368));
    goto next_group;
    }
    c.r[4].d[0] = sext(LW(c.r[6].w[0] + 20));
    goto have_texture;
rule_b:;
    c.r[2].d[0] = 3;
    { bool k = c.r[7].d[0] == c.r[2].d[0];
    c.r[11].d[0] = sext(LW(sp + 304));
    if (k) {
    goto texture;
    }
    }
    if (c.r[11].d[0] == c.r[5].d[0]) {
    c.r[8].d[0] = sext(LW(sp + 368));
    goto next_group;
    }
    c.r[4].d[0] = sext(LW(c.r[6].w[0] + 20));
    goto have_texture;
rule_c:;
    c.r[2].d[0] = sext(LW(sp + 304));
    if (c.r[2].d[0] != c.r[5].d[0]) {
    c.r[4].d[0] = sext(LW(c.r[6].w[0] + 20));
    goto have_texture;
    }
    c.r[3].d[0] = sext(LW(sp + 300));
    c.r[2].d[0] = sext(LW(c.r[3].w[0] + 448));
    if (c.r[2].d[0] != 0) {
    c.r[8].d[0] = sext(LW(sp + 368));
    goto next_group;
    }
    c.r[4].d[0] = sext(LW(c.r[6].w[0] + 20));
    goto have_texture;
no_car:;
    c.r[6].d[0] = sext(LW(c.r[8].w[0] + 8));
texture:;
    c.r[4].d[0] = sext(LW(c.r[6].w[0] + 20));
have_texture:;
    c.f[0].u = LW(c.r[6].w[0] + 56);
    lui_f(c, 2, 0x3f800000);
    SW(sp + 372, c.r[4].w[0]);
    c.f[28].f = ee_div(c.f[2].f, c.f[0].f);
    { bool k = c.r[4].d[0] == 0;
    c.r[2].d[0] = sext(LW(c.r[8].w[0] + 12));
    if (k) {
    goto skip_group;
    }
    }
    c.r[5].d[0] = sext(LW(sp + 320));
    { bool k = c.r[5].d[0] == 0;
    if (k) {
    goto curves;
    }
    }
    if (c.r[2].d[0] != c.r[5].d[0]) {
    c.r[8].d[0] = sext(LW(sp + 368));
    goto next_group;
    }
curves:;
    c.vf[1].q = LQ(c.r[6].w[0] + 256);
    c.vf[2].q = LQ(c.r[6].w[0] + 272);
    c.vf[3].q = LQ(c.r[6].w[0] + 288);
    c.vf[4].q = LQ(c.r[6].w[0] + 304);
    SQ(sp + 32, c.vf[1].q);
    SQ(sp + 48, c.vf[2].q);
    SQ(sp + 64, c.vf[3].q);
    SQ(sp + 80, c.vf[4].q);
    c.vf[1].q = LQ(c.r[6].w[0] + 320);
    c.vf[2].q = LQ(c.r[6].w[0] + 336);
    c.vf[3].q = LQ(c.r[6].w[0] + 352);
    c.vf[4].q = LQ(c.r[6].w[0] + 368);
    SQ(sp + 96, c.vf[1].q);
    c.f[3].u = 0;
    SQ(sp + 112, c.vf[2].q);
    SQ(sp + 128, c.vf[3].q);
    SQ(sp + 144, c.vf[4].q);
    c.f[23].u = LW(c.r[6].w[0] + 140);
    feq_(c, 23, 3);
    { bool k = !fc_(c);
    c.f[27].u = LW(c.r[6].w[0] + 128);
    if (k) {
    goto sheet;
    }
    }
    lui_f(c, 23, 0x44000000);
sheet:;
    c.r[5].d[0] = (u64)((s64)(s8)LB(c.r[6].w[0] + 26));
    c.r[2].d[0] = 1;
    c.r[6].d[0] = (u64)((s64)(s8)LB(c.r[6].w[0] + 25));
    c.r[3].d[0] = sext(-1);
    c.r[4].d[0] = sext(c.r[2].w[0] << (c.r[5].w[0] & 31));
    c.r[7].d[0] = sext(LW(c.r[28].w[0] - 19384));
    c.r[5].d[0] = (u64)(c.r[3].d[0] << (c.r[5].w[0] & 63));
    SW(sp + 376, c.r[6].w[0]);
    c.r[2].d[0] = sext(c.r[2].w[0] << (c.r[6].w[0] & 31));
    c.r[3].d[0] = (u64)(c.r[3].d[0] << (c.r[6].w[0] & 63));
    c.r[6].d[0] = sext(LW(c.r[28].w[0] - 19388));
    c.r[3].d[0] = (u64)(c.r[3].d[0] << 32);
    c.r[3].d[0] = (u64)((s64)c.r[3].d[0] >> 32);
    c.r[5].d[0] = (u64)(c.r[5].d[0] << 32);
    c.r[5].d[0] = (u64)((s64)c.r[5].d[0] >> 32);
    c.r[3].d[0] = ~c.r[3].d[0];
    c.r[5].d[0] = ~c.r[5].d[0];
    SW(sp + 388, c.r[6].w[0]);
    SW(sp + 380, c.r[3].w[0]);
    cvt_s_w(c, 0, c.r[4].w[0]);
    SW(sp + 384, c.r[5].w[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[26].u = c.f[3].u;
    c.r[17].d[0] = sext(c.r[6].w[0] + 16);
    c.r[20].d[0] = sext(LW(c.r[8].w[0] + 20));
    c.f[25].f = ee_div(c.f[2].f, c.f[0].f);
    c.r[8].d[0] = sext(c.r[8].w[0] + 20);
    c.f[24].f = ee_div(c.f[2].f, c.f[1].f);
    SW(sp + 392, c.r[7].w[0]);
    SW(sp + 396, c.r[8].w[0]);
    { bool k = c.r[20].d[0] == c.r[8].d[0];
    SW(sp + 400, 0);
    if (k) {
    goto close;
    }
    }
    goto room;
no_sprites:;
    SW(sp + 400, 0);
room:;
    c.r[2].d[0] = sext(c.r[7].w[0] - c.r[17].w[0]);
    c.r[2].d[0] = sext((s32)c.r[2].w[0] >> 2);
    c.r[2].d[0] = (u64)((s64)c.r[2].d[0] < 33);
    { bool k = c.r[2].d[0] != 0;
    c.r[5].d[0] = sext(LW(sp + 400));
    if (k) {
    goto close_loaded;
    }
    }
    c.r[8].d[0] = sext(sp + 160);
    SW(sp + 408, c.r[8].w[0]);
    c.r[11].d[0] = sext(LW(c.r[20].w[0] + 0));
particle:;
    SW(sp + 404, c.r[11].w[0]);
    c.r[2].d[0] = (u64)((s64)(s16)LH(c.r[20].w[0] + 8));
    lui_f(c, 4, 0x3a800000);
    cvt_s_w(c, 0, c.r[2].w[0]);
    c.f[2].u = LW(c.r[20].w[0] + 16);
    c.f[3].u = LW(c.r[20].w[0] + 20);
    c.f[5].u = LW(c.r[20].w[0] + 24);
    fmul_(c, 0, 0, 4);
    c.r[4].d[0] = sext(LW(sp + 408));
    lui_f(c, 1, 0x3f800000);
    c.r[5].d[0] = sext(LW(sp + 312));
    c.r[2].d[0] = c.r[4].d[0];
    fmul_(c, 0, 0, 28);
    SW(sp + 160, c.f[2].u);
    SW(sp + 164, c.f[3].u);
    SW(sp + 168, c.f[5].u);
    SW(c.r[2].w[0] + 12, c.f[1].u);
    fsub_(c, 22, 1, 0);
    c.r[31].d[0] = 0x129188;
    F_0011b3b8(c); 
    if (c.r[2].d[0] != 0) {
    c.r[20].d[0] = sext(LW(sp + 404));
    goto next_particle_loaded;
    }
    c.r[5].d[0] = sext(LW(sp + 308));
    c.r[4].d[0] = sext(sp + 192);
    c.r[6].d[0] = sext(LW(sp + 408));
    c.r[31].d[0] = 0x1291a0;
    F_0011b2c0(c); 
    c.r[5].d[0] = sext(LW(sp + 316));
    c.r[4].d[0] = sext(sp + 176);
    c.r[6].d[0] = sext(LW(sp + 408));
    c.r[31].d[0] = 0x1291b0;
    F_0011b350(c); 
    c.r[4].d[0] = sext(sp + 208);
    c.r[5].d[0] = sext(sp + 96);
    c.f[12].u = c.f[22].u;
    c.r[31].d[0] = 0x1291c0;
    F_00126af8(c); 
    c.f[1].u = LW(sp + 208);
    c.f[0].u = 0;
    flt_(c, 0, 1);
    { bool k = !fc_(c);
    c.f[21].u = c.f[0].u;
    if (k) {
    goto size_clamp;
    }
    }
    fmul_(c, 1, 1, 29);
    c.f[0].u = LW(sp + 200);
    c.f[21].f = ee_div(c.f[1].f, c.f[0].f);
size_clamp:;
    flt_(c, 23, 21);
    if (fc_(c)) {
    c.f[21].u = c.f[23].u;
    goto size_checked;
    }
size_checked:;
    lui_f(c, 0, 0x3f800000);
    flt_(c, 0, 21);
    { bool k = !fc_(c);
    c.f[4].u = LW(sp + 200);
    if (k) {
    goto next_particle;
    }
    }
    flt_(c, 4, 27);
    { bool k = !fc_(c);
    c.f[0].u = LW(sp + 212);
    if (k) {
    goto next_particle;
    }
    }
    c.r[4].d[0] = LH(c.r[20].w[0] + 10);
    c.r[2].d[0] = cvt_w_s(c, 1, 0);
    c.r[3].d[0] = c.r[4].d[0] & 0x1;
    { bool k = c.r[3].d[0] != 0;
    c.r[2].d[0] = c.r[2].d[0] & 0xffff;
    if (k) {
    goto angle_back;
    }
    }
    c.r[2].d[0] = sext(c.r[4].w[0] + c.r[2].w[0]);
    goto angle_done;
angle_back:;
    c.r[2].d[0] = sext(c.r[4].w[0] - c.r[2].w[0]);
angle_done:;
    c.r[4].d[0] = c.r[2].d[0] & 0xffff;
    c.f[0].u = LW(sp + 176);
    c.r[2].d[0] = sext(0xfff0000u);
    c.r[3].d[0] = sext(LW(sp + 184));
    c.r[19].d[0] = cvt_w_s(c, 1, 0);
    c.r[2].d[0] = c.r[2].d[0] | 0xffff;
    c.r[5].d[0] = sext(LW(sp + 328));
    c.r[3].d[0] = (u64)(c.r[3].d[0] & c.r[2].d[0]);
    c.f[0].u = LW(sp + 180);
    c.r[25].d[0] = sext((s32)c.r[3].w[0] >> (c.r[5].w[0] & 31));
    c.r[18].d[0] = cvt_w_s(c, 1, 0);
    if (c.r[4].d[0] != 0) {
    SQ(sp + 432, c.r[25].q);
    goto rotated;
    }
    lui_f(c, 0, 0x41000000);
    c.r[4].d[0] = sext(c.r[19].w[0] << 4);
    c.r[5].d[0] = sext(c.r[18].w[0] << 4);
    fmul_(c, 1, 30, 0);
    fmul_(c, 0, 31, 0);
    fmul_(c, 1, 21, 1);
    fmul_(c, 0, 21, 0);
    c.r[3].d[0] = cvt_w_s(c, 2, 1);
    c.r[2].d[0] = cvt_w_s(c, 3, 0);
    c.r[21].d[0] = sext(c.r[5].w[0] + c.r[3].w[0]);
    c.r[19].d[0] = sext(c.r[4].w[0] + c.r[2].w[0]);
    c.r[16].d[0] = sext(c.r[4].w[0] - c.r[2].w[0]);
    c.r[18].d[0] = sext(c.r[5].w[0] - c.r[3].w[0]);
    c.r[23].d[0] = c.r[16].d[0];
    c.r[22].d[0] = c.r[18].d[0];
    c.r[30].d[0] = c.r[19].d[0];
    c.r[9].d[0] = c.r[21].d[0];
    goto sprite;
rotated:;
    cvt_s_w(c, 20, c.r[4].w[0]);
    c.f[0].u = LW(c.r[28].w[0] - 32080);
    c.f[12].u = LW(c.r[28].w[0] - 32076);
    fmul_(c, 20, 20, 0);
    c.f[12].f = ee_add(c.f[20].f, c.f[12].f);
    c.r[31].d[0] = 0x12930c;
    F_0011b6e0(c); 
    c.r[16].d[0] = sext(c.f[0].u);  // mfc1
    c.f[12].u = c.f[20].u;
    c.r[31].d[0] = 0x129318;
    F_0011b6e0(c); 
    c.f[1].u = c.f[0].u ^ 0x80000000u;
    lui_f(c, 2, 0x41000000);
    c.r[2].d[0] = sext(c.f[21].u);  // mfc1
    c.r[3].d[0] = 0;
    c.r[6].d[0] = sext(0x3f800000u);
    MMI_pextlw(c, 8, 2, 2, 18);
    c.r[7].d[0] = sext(c.f[1].u);  // mfc1
    MMI_pextlw(c, 11, 6, 3, 18);
    c.f[1].u = c.f[21].u ^ 0x80000000u;
    MMI_pextlw(c, 12, 16, 7, 18);
    MMI_pextlw(c, 4, 3, 3, 18);
    c.r[5].d[0] = sext(c.f[0].u);  // mfc1
    MMI_pextlw(c, 10, 3, 6, 18);
    MMI_pextlw(c, 9, 5, 16, 18);
    c.r[7].d[0] = sext(c.f[1].u);  // mfc1
    c.r[14].d[0] = sext(c.r[19].w[0] << 4);
    MMI_pextlw(c, 13, 2, 7, 18);
    fmul_(c, 1, 30, 2);
    MMI_pextlw(c, 2, 3, 3, 18);
    fmul_(c, 2, 31, 2);
    c.r[3].d[0] = sext(c.f[21].u);  // mfc1
    MMI_pextlw(c, 5, 7, 7, 18);
    MMI_pextlw(c, 6, 7, 3, 18);
    c.r[15].d[0] = sext(c.r[18].w[0] << 4);
    MMI_pcpyld(c, 7, 11, 4, 14);
    c.r[3].d[0] = sext(c.f[2].u);  // mfc1
    c.vf[10].q = c.r[7].q;
    c.r[11].d[0] = sext(c.f[1].u);  // mfc1
    MMI_pextlw(c, 7, 11, 3, 18);
    MMI_pcpyld(c, 8, 2, 8, 14);
    MMI_pcpyld(c, 11, 2, 9, 14);
    MMI_pcpyld(c, 3, 2, 12, 14);
    c.vf[7].q = c.r[11].q;
    cvt_s_w(c, 1, c.r[14].w[0]);
    MMI_pcpyld(c, 11, 10, 4, 14);
    cvt_s_w(c, 0, c.r[15].w[0]);
    c.vf[8].q = c.r[3].q;
    MMI_pcpyld(c, 5, 2, 5, 14);
    c.vf[9].q = c.r[11].q;
    MMI_pcpyld(c, 6, 2, 6, 14);
    c.vf[1].q = c.r[8].q;
    MMI_pcpyld(c, 2, 2, 13, 14);
    c.vf[2].q = c.r[5].q;
    VU_vmulax(c, vop(0xf, 1, 7, 0, 0));
    VU_vmadday(c, vop(0xf, 1, 8, 0, 1));
    VU_vmaddaz(c, vop(0xf, 1, 9, 0, 2));
    VU_vmaddw(c, vop(0xf, 1, 10, 6, 3));
    c.vf[3].q = c.r[6].q;
    c.r[4].d[0] = sext(c.f[0].u);  // mfc1
    c.r[8].d[0] = sext(c.f[1].u);  // mfc1
    VU_vmulax(c, vop(0xf, 2, 7, 0, 0));
    VU_vmadday(c, vop(0xf, 2, 8, 0, 1));
    VU_vmaddaz(c, vop(0xf, 2, 9, 0, 2));
    VU_vmaddw(c, vop(0xf, 2, 10, 1, 3));
    MMI_pcpyld(c, 11, 0, 7, 14);
    MMI_pextlw(c, 3, 4, 8, 18);
    c.vf[5].q = c.r[2].q;
    VU_vmulax(c, vop(0xf, 3, 7, 0, 0));
    VU_vmadday(c, vop(0xf, 3, 8, 0, 1));
    VU_vmaddaz(c, vop(0xf, 3, 9, 0, 2));
    VU_vmaddw(c, vop(0xf, 3, 10, 2, 3));
    MMI_pcpyld(c, 2, 0, 3, 14);
    c.vf[4].q = c.r[11].q;
    VU_vmulax(c, vop(0xf, 5, 7, 0, 0));
    VU_vmadday(c, vop(0xf, 5, 8, 0, 1));
    VU_vmaddaz(c, vop(0xf, 5, 9, 0, 2));
    VU_vmaddw(c, vop(0xf, 5, 10, 3, 3));
    VU_vmul(c, vop(0xc, 4, 6, 6));
    c.vf[5].q = c.r[2].q;
    VU_vmul(c, vop(0xc, 4, 1, 1));
    VU_vmul(c, vop(0xc, 4, 2, 2));
    VU_vmul(c, vop(0xc, 4, 3, 3));
    VU_vadd(c, vop(0xc, 5, 1, 1));
    VU_vadd(c, vop(0xc, 5, 6, 6));
    VU_vadd(c, vop(0xc, 5, 2, 2));
    VU_vadd(c, vop(0xc, 5, 3, 3));
    VU_vftoi0(c, vop(0xf, 4, 1, 0));
    VU_vftoi0(c, vop(0xf, 5, 2, 0));
    VU_vftoi0(c, vop(0xf, 1, 3, 0));
    VU_vftoi0(c, vop(0xf, 2, 6, 0));
    c.r[5].q = c.vf[4].q;
    c.f[4].u = LW(sp + 200);
    c.r[6].q = c.vf[5].q;
    MMI_prot3w(c, 2, 0, 5, 31);
    c.r[7].q = c.vf[1].q;
    MMI_prot3w(c, 3, 0, 6, 31);
    c.r[8].q = c.vf[2].q;
    MMI_prot3w(c, 4, 0, 7, 31);
    SQ(sp + 224, c.vf[7].q);
    MMI_prot3w(c, 9, 0, 8, 31);
    SQ(sp + 240, c.vf[8].q);
    c.r[18].d[0] = c.r[2].d[0];
    SQ(sp + 256, c.vf[9].q);
    c.r[22].d[0] = c.r[3].d[0];
    SQ(sp + 272, c.vf[10].q);
    c.r[21].d[0] = c.r[4].d[0];
    c.r[25].q = LQ(sp + 432);
    c.r[16].d[0] = c.r[5].d[0];
    c.r[19].d[0] = c.r[6].d[0];
    c.r[23].d[0] = c.r[7].d[0];
    c.r[30].d[0] = c.r[8].d[0];
sprite:;
    c.r[2].d[0] = cvt_w_s(c, 0, 4);
    c.f[12].u = c.f[22].u;
    cvt_s_w(c, 0, c.r[2].w[0]);
    c.r[4].d[0] = sext(sp + 224);
    c.r[2].d[0] = sext(LW(sp + 400));
    c.r[5].d[0] = sext(sp + 32);
    SQ(sp + 416, c.r[9].q);
    c.r[2].d[0] = sext(c.r[2].w[0] + 1);
    c.f[26].f = ee_add(c.f[26].f, c.f[0].f);
    SW(sp + 400, c.r[2].w[0]);
    SQ(sp + 432, c.r[25].q);
    c.r[31].d[0] = 0x129508;
    F_00126af8(c); 
    c.r[6].d[0] = LB(c.r[20].w[0] + 31);
    c.vf[1].q = LQ(sp + 224);
    c.vf[2].q = LQ(sp + 336);
    c.r[2].d[0] = 84;
    SW(c.r[17].w[0] + 0, c.r[2].w[0]);
    VU_vmini(c, vop(0xf, 2, 1, 1));
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.vf[2].q = LQ(sp + 352);
    c.r[3].d[0] = sext(LW(sp + 380));
    VU_vmax(c, vop(0xf, 2, 1, 1));
    c.r[7].d[0] = sext(LW(sp + 376));
    VU_vftoi0(c, vop(0xf, 2, 1, 0));
    c.r[2].d[0] = (u64)(c.r[6].d[0] & c.r[3].d[0]);
    c.r[8].d[0] = sext(LW(sp + 384));
    c.r[4].q = c.vf[2].q;
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.sa = ((0 & 15) ^ (12 & 15)) * 8;
    MMI_qfsrv(c, 5, 0, 4, 27);
    MMI_prot3w(c, 3, 0, 4, 31);
    MMI_pextuw(c, 2, 2, 4, 18);
    c.r[6].d[0] = sext((s32)c.r[6].w[0] >> (c.r[7].w[0] & 31));
    c.r[6].d[0] = (u64)(c.r[6].d[0] & c.r[8].d[0]);
    c.r[2].d[0] = sext(c.r[2].w[0] << 16);
    cvt_s_w(c, 0, c.r[6].w[0]);
    c.r[5].d[0] = sext(c.r[5].w[0] << 24);
    c.r[3].d[0] = sext(c.r[3].w[0] << 8);
    SW(c.r[17].w[0] + 0, 0);
    c.r[3].d[0] = (u64)(c.r[3].d[0] | c.r[2].d[0]);
    fmul_(c, 1, 1, 24);
    c.r[5].d[0] = (u64)(c.r[5].d[0] | c.r[4].d[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[5].d[0] = (u64)(c.r[5].d[0] | c.r[3].d[0]);
    fmul_(c, 0, 0, 25);
    SW(c.r[17].w[0] + 0, c.r[5].w[0]);
    c.r[2].d[0] = sext(0x3f800000u);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[11].d[0] = sext(c.f[1].u);  // mfc1
    SW(c.r[17].w[0] + 0, c.r[2].w[0]);
    c.r[3].d[0] = sext(c.r[18].w[0] << 16);
    c.r[2].d[0] = sext(c.f[0].u);  // mfc1
    c.r[8].d[0] = c.r[11].d[0];
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.f[1].f = ee_add(c.f[1].f, c.f[24].f);
    SW(c.r[17].w[0] + 0, c.r[8].w[0]);
    c.r[5].d[0] = c.r[2].d[0];
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[2].d[0] = c.r[16].d[0] & 0xffff;
    SW(c.r[17].w[0] + 0, c.r[5].w[0]);
    c.r[3].d[0] = (u64)(c.r[3].d[0] | c.r[2].d[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[7].d[0] = sext(c.f[1].u);  // mfc1
    SW(c.r[17].w[0] + 0, c.r[3].w[0]);
    c.r[2].d[0] = c.r[19].d[0] & 0xffff;
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[4].d[0] = sext(c.r[22].w[0] << 16);
    c.r[25].q = LQ(sp + 432);
    c.r[4].d[0] = (u64)(c.r[4].d[0] | c.r[2].d[0]);
    c.f[0].f = ee_add(c.f[0].f, c.f[25].f);
    c.r[2].d[0] = c.r[23].d[0] & 0xffff;
    SW(c.r[17].w[0] + 0, c.r[25].w[0]);
    c.r[3].d[0] = sext(c.r[21].w[0] << 16);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[3].d[0] = (u64)(c.r[3].d[0] | c.r[2].d[0]);
    SW(c.r[17].w[0] + 0, c.r[7].w[0]);
    c.r[2].d[0] = c.r[30].d[0] & 0xffff;
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[6].d[0] = sext(c.f[0].u);  // mfc1
    SW(c.r[17].w[0] + 0, c.r[5].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[9].q = LQ(sp + 416);
    SW(c.r[17].w[0] + 0, c.r[4].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    c.r[5].d[0] = sext(c.r[9].w[0] << 16);
    SW(c.r[17].w[0] + 0, c.r[25].w[0]);
    c.r[5].d[0] = (u64)(c.r[5].d[0] | c.r[2].d[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[8].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[6].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[3].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[25].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[7].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[6].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[5].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
    SW(c.r[17].w[0] + 0, c.r[25].w[0]);
    c.r[17].d[0] = sext(c.r[17].w[0] + 4);
next_particle:;
    c.r[20].d[0] = sext(LW(sp + 404));
next_particle_loaded:;
    c.r[3].d[0] = sext(LW(sp + 396));
    { bool k = c.r[20].d[0] == c.r[3].d[0];
    c.r[4].d[0] = sext(LW(sp + 392));
    if (k) {
    goto close;
    }
    }
    c.r[2].d[0] = sext(c.r[4].w[0] - c.r[17].w[0]);
    c.r[2].d[0] = sext((s32)c.r[2].w[0] >> 2);
    c.r[2].d[0] = (u64)((s64)c.r[2].d[0] < 33);
    if (c.r[2].d[0] == 0) {
    c.r[11].d[0] = sext(LW(c.r[20].w[0] + 0));
    if (g_irq_pending) { ps2_take_interrupts(c);  }
    goto particle;
    }
close:;
    c.r[5].d[0] = sext(LW(sp + 400));
close_loaded:;
    { bool k = c.r[5].d[0] == 0;
    c.r[6].d[0] = sext(LW(sp + 392));
    if (k) {
    goto skip_group;
    }
    }
    c.r[2].d[0] = sext(c.r[6].w[0] - c.r[17].w[0]);
    c.r[2].d[0] = sext((s32)c.r[2].w[0] >> 2);
    c.r[2].d[0] = (u64)((s64)c.r[2].d[0] < 33);
    { bool k = c.r[2].d[0] != 0;
    c.r[8].d[0] = sext(LW(sp + 368));
    if (k) {
    goto next_group;
    }
    }
    c.r[8].d[0] = 84;
    c.r[2].d[0] = sext(0x4000000u);
    c.r[4].d[0] = sext(c.r[8].w[0] << 15);
    c.r[3].d[0] = sext(0xa0000000u);
    c.r[7].d[0] = sext(LW(sp + 400));
    c.r[4].d[0] = (u64)(c.r[4].d[0] | c.r[2].d[0]);
    c.r[3].d[0] = c.r[3].d[0] | 0x4000;
    c.r[11].d[0] = sext(LW(sp + 400));
    c.r[4].d[0] = (u64)(c.r[4].d[0] | c.r[3].d[0]);
    c.r[5].d[0] = 5;
    c.r[3].d[0] = sext(LW(sp + 388));
    c.r[5].d[0] = opl_mult(c, c.r[7].w[0], c.r[5].w[0], 0);
    cvt_s_w(c, 0, LW(sp + 400));
    c.r[2].d[0] = c.r[11].d[0] | 0x8000;
    SW(c.r[3].w[0] + 0, c.r[2].w[0]);
    c.r[6].d[0] = sext(0x42420000u);
    c.r[7].d[0] = sext(LW(c.r[28].w[0] - 19384));
    c.r[6].d[0] = c.r[6].d[0] | 0x4210;
    c.r[11].d[0] = sext(LW(sp + 388));
    c.r[8].d[0] = sext(c.r[5].w[0] + 1);
    c.r[5].d[0] = 66;
    c.f[12].f = ee_div(c.f[26].f, c.f[0].f);
    c.r[3].d[0] = (u64)(c.r[7].d[0] < c.r[17].d[0]);
    SW(c.r[11].w[0] + 4, c.r[4].w[0]);
    SW(c.r[11].w[0] + 8, c.r[6].w[0]);
    { bool k = c.r[3].d[0] == 0;
    SW(c.r[11].w[0] + 12, c.r[5].w[0]);
    if (k) {
    goto attach;
    }
    }
    c.r[2].d[0] = sext(LW(c.r[28].w[0] - 19368));
    c.r[3].d[0] = sext(c.r[7].w[0] - c.r[17].w[0]);
    c.r[4].d[0] = 1;
    c.r[2].d[0] = sext(c.r[2].w[0] + c.r[3].w[0]);
    SW(c.r[28].w[0] - 19372, c.r[4].w[0]);
    SW(c.r[28].w[0] - 19368, c.r[2].w[0]);
attach:;
    c.r[2].d[0] = sext(LW(sp + 324));
    c.r[6].d[0] = c.r[8].d[0] & 0xffff;
    c.r[3].d[0] = sext(LW(sp + 400));
    c.r[4].d[0] = sext(LW(sp + 372));
    c.r[2].d[0] = sext(c.r[2].w[0] + c.r[3].w[0]);
    c.r[5].d[0] = sext(LW(sp + 388));
    SW(c.r[28].w[0] - 19388, c.r[17].w[0]);
    SW(sp + 324, c.r[2].w[0]);
    c.r[31].d[0] = 0x129788;
    F_00110378(c); 
skip_group:;
    c.r[8].d[0] = sext(LW(sp + 368));
next_group:;
    c.r[4].d[0] = sext(LW(sp + 288));
    if (c.r[8].d[0] != c.r[4].d[0]) {
    c.r[3].d[0] = sext(LW(c.r[8].w[0] + 0));
    if (g_irq_pending) { ps2_take_interrupts(c);  }
    goto group;
    }
finish:;
    c.r[31].d[0] = 0x1297a0;
    F_00250f38(c); 
    c.r[4].d[0] = sext(LW(sp + 296));
    c.r[5].d[0] = c.r[2].d[0];
    c.r[31].d[0] = 0x1297ac;
    F_00250f48(c); 
    c.r[5].d[0] = sext(LW(sp + 288));
    c.r[6].d[0] = sext(LW(sp + 324));
    c.f[1].u = LW(c.r[5].w[0] + 88);
    c.r[2].d[0] = sext(LW(c.r[5].w[0] + 84));
    c.f[1].f = ee_add(c.f[1].f, c.f[0].f);
    c.r[2].d[0] = sext(c.r[2].w[0] + c.r[6].w[0]);
    SW(c.r[5].w[0] + 84, c.r[2].w[0]);
    SW(c.r[5].w[0] + 88, c.f[1].u);
epilogue:;
    c.r[31].d[0] = LD(sp + 592);
    c.r[30].d[0] = LD(sp + 576);
    c.r[23].d[0] = LD(sp + 560);
    c.r[22].d[0] = LD(sp + 544);
    c.r[21].d[0] = LD(sp + 528);
    c.r[20].d[0] = LD(sp + 512);
    c.r[19].d[0] = LD(sp + 496);
    c.r[18].d[0] = LD(sp + 480);
    c.r[17].d[0] = LD(sp + 464);
    c.r[16].d[0] = LD(sp + 448);
    c.f[31].u = LW(sp + 696);
    c.f[30].u = LW(sp + 688);
    c.f[29].u = LW(sp + 680);
    c.f[28].u = LW(sp + 672);
    c.f[27].u = LW(sp + 664);
    c.f[26].u = LW(sp + 656);
    c.f[25].u = LW(sp + 648);
    c.f[24].u = LW(sp + 640);
    c.f[23].u = LW(sp + 632);
    c.f[22].u = LW(sp + 624);
    c.f[21].u = LW(sp + 616);
    c.f[20].u = LW(sp + 608);
    c.r[29].d[0] = sext(sp + 704); 
}



// ---- a burst of particles: AcidEffectSystem::TriggerEmitter (acidfxe.cpp) ----

}  // namespace

void F_0011b888(Ctx &c);  // void eRotateX(bMatrix4 *, bMatrix4 *, unsigned short)
void F_0011b950(Ctx &c);  // void eRotateY(bMatrix4 *, bMatrix4 *, unsigned short)
void F_0011ba18(Ctx &c);  // void eRotateZ(bMatrix4 *, bMatrix4 *, unsigned short) (hooked)
void F_00257c60(Ctx &c);  // void *bMalloc(SlotPool *)
void F_00257d10(Ctx &c);  // int bIsSlotPoolFull(SlotPool *)
void F_0025a540(Ctx &c);  // float bSin(unsigned short) (hooked: the native bSin_angle)
void F_0025a610(Ctx &c);  // float bCos(unsigned short)

namespace {

// void AcidEffectSystem::TriggerEmitter(AcidEmitter *e, float t, Car *car), 0x127700. The emitter: State 16, RemainingCycleTime 20,
// EmissionCountdown 24, EmitterData 28, its last group 32, RandomSeed 36, its matrix 48..111 (its place at 96), the car's velocity
// for the inherited motion 112..120. The emitter data: the spread's kind 24, the sheet's width 25 and height 26, a random frame 28
// and the frames' count 29, MotionLive 30, the rate and the spread's numbers 48..84, the far limit 128. The pools: particles
// gp - 23528, groups gp - 23524; the random seed for a new emitter gp - 23504.
//   no data: nothing. Near: any of the system's three interest points (the cameras, +16) within the far limit of the emitter's
//   place; a new seed (from the game's own) when the emitter has none; not near: nothing
//   the time: t, or the remaining cycle when that is shorter (State 1) or -t for a negative one; while the countdown is below it:
//   the emitter's group (its last one if still its own and on the same car, else a new one from the pool, put last in the
//   system's active groups) and for each particle due (the time goes down by its interval, 1 / the rate from +48 and +52 by the
//   random, at most 240): its direction (the spread's kind +24 not 0: two random angles through bCos / bSin and eRotateY; 0: three
//   through eRotateX/Y/Z), its place by the emitter's matrix (eMulVector), its speed, life and frame by the random, the motion of
//   the emitter (+112) inherited unless MotionLive (+30); a particle from the pool (none when the emitter's +40 is set or the
//   pool is full), put last in the group's list, with its life (ticks), angle, speed (128ths), inherit, place, direction (127ths)
//   and frame; a new group left empty goes back (its deleting destructor); the countdown left over and the seed kept in the emitter
void AcidEffectSystem_TriggerEmitter(Ctx &c)
{
    const u32 sp = c.r[29].w[0] - 560;
    c.r[29].d[0] = sext(sp); 
    SD(sp + 368, c.r[20].d[0]);
    SD(sp + 320, c.r[17].d[0]);
    c.r[20].d[0] = c.r[5].d[0];
    SD(sp + 304, c.r[16].d[0]);
    c.r[17].d[0] = c.r[6].d[0];
    SD(sp + 448, c.r[31].d[0]);
    c.r[16].d[0] = c.r[4].d[0];
    SD(sp + 432, c.r[30].d[0]);
    SD(sp + 416, c.r[23].d[0]);
    SD(sp + 400, c.r[22].d[0]);
    SD(sp + 352, c.r[19].d[0]);
    SD(sp + 336, c.r[18].d[0]);
    SW(sp + 552, c.f[31].u);
    SW(sp + 544, c.f[30].u);
    SW(sp + 536, c.f[29].u);
    SW(sp + 528, c.f[28].u);
    SW(sp + 520, c.f[27].u);
    SW(sp + 512, c.f[26].u);
    SW(sp + 504, c.f[25].u);
    SW(sp + 496, c.f[24].u);
    SW(sp + 488, c.f[23].u);
    SW(sp + 480, c.f[22].u);
    SW(sp + 472, c.f[21].u);
    SW(sp + 464, c.f[20].u);
    SD(sp + 384, c.r[21].d[0]);
    c.r[21].d[0] = sext(LW(c.r[20].w[0] + 28));
    { bool k = c.r[21].d[0] == 0;
    SW(sp + 208, c.f[12].u);
    if (k) {
    goto no_data;
    }
    }
    c.f[1].u = LW(c.r[21].w[0] + 128);
    c.r[5].d[0] = 0;
    c.r[6].d[0] = sext(LW(c.r[20].w[0] + 36));
    c.r[4].d[0] = 0;
    c.vf[3].q = LQ(c.r[20].w[0] + 96);
    c.r[3].d[0] = sext(c.r[16].w[0] + 16);
near_camera:;
    c.vf[2].q = LQ(c.r[3].w[0] + 0);
    VU_vmove(c, vop(0xf, 1, 3, 12));
    VU_vsub(c, vop(0xf, 2, 1, 1));
    VU_vmul(c, vop(0xe, 1, 1, 1));
    VU_vaddy(c, vop(0x8, 1, 1, 2, 1));
    VU_vaddz(c, vop(0x8, 1, 2, 2, 2));
    c.r[2].q = c.vf[2].q;
    c.f[0].u = c.r[2].w[0];
    FPL_sqrt_s(c, c.f[0], c.f[0], c.f[0]);
    flt_(c, 0, 1);
    if (fc_(c)) {
    c.r[5].d[0] = 1;
    goto near_next;
    }
near_next:;
    c.r[3].d[0] = sext(c.r[3].w[0] + 16);
    { bool k = c.r[5].d[0] != 0;
    c.r[4].d[0] = sext(c.r[4].w[0] + 1);
    if (k) {
    goto near_done;
    }
    }
    c.r[2].d[0] = (u64)((s64)c.r[4].d[0] < 3);
    { bool k = c.r[2].d[0] != 0;
    if (k) {
    if (g_irq_pending) { ps2_take_interrupts(c);  }
    goto near_camera;
    }
    }
near_done:;
    { bool k = c.r[6].d[0] != 0;
    c.r[2].d[0] = sext(LW(c.r[28].w[0] - 23504));
    if (k) {
    goto seeded;
    }
    }
    c.r[3].d[0] = sext(c.r[2].w[0] << 17);
    c.r[2].d[0] = (u64)(c.r[2].d[0] ^ c.r[3].d[0]);
    c.r[4].d[0] = sext(c.r[2].w[0] >> 13);
    c.r[2].d[0] = (u64)(c.r[2].d[0] ^ c.r[4].d[0]);
    c.r[3].d[0] = sext(c.r[2].w[0] << 5);
    c.r[2].d[0] = (u64)(c.r[2].d[0] ^ c.r[3].d[0]);
    c.r[3].d[0] = sext(c.r[2].w[0] << 1);
    SW(c.r[28].w[0] - 23504, c.r[2].w[0]);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    if ((s64)c.r[2].d[0] < 0) {
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    goto seed_high;
    }
    cvt_s_w(c, 1, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto seed_scaled;
    }
    }
seed_high:;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[1].f = ee_add(c.f[1].f, c.f[1].f);
seed_scaled:;
    lui_f(c, 0, 0x30000000);
    fmul_(c, 0, 1, 0);
    lui_f(c, 1, 0x4f000000);
    fmul_(c, 0, 0, 1);
    c.r[2].d[0] = cvt_w_s(c, 2, 0);
    SW(c.r[20].w[0] + 36, c.r[2].w[0]);
seeded:;
    { bool k = c.r[5].d[0] == 0;
    c.r[3].d[0] = sext(LW(c.r[20].w[0] + 16));
    if (k) {
    goto no_data;
    }
    }
    c.r[2].d[0] = 1;
    { bool k = c.r[3].d[0] == c.r[2].d[0];
    c.f[1].u = LW(sp + 208);
    if (k) {
    goto time;
    }
    }
    c.f[0].u = 0;
    flt_(c, 1, 0);
    { bool k = !fc_(c);
    c.r[31].d[0] = LD(sp + 448);
    if (k) {
    goto epilogue;
    }
    }
time:;
    c.f[1].u = 0;
    c.f[26].u = LW(sp + 208);
    fle_(c, 1, 26);
    { bool k = !fc_(c);
    c.f[0].u = LW(c.r[20].w[0] + 20);
    if (k) {
    goto time_back;
    }
    }
    feq_(c, 0, 1);
    if (fc_(c)) {
    c.f[20].u = LW(c.r[20].w[0] + 24);
    goto countdown_loaded;
    }
    flt_(c, 0, 26);
    if (fc_(c)) {
    c.f[26].u = c.f[0].u;
    goto countdown;
    }
    c.f[20].u = LW(c.r[20].w[0] + 24);
    goto countdown_loaded;
time_back:;
    c.f[26].u = c.f[26].u ^ 0x80000000u;
countdown:;
    c.f[20].u = LW(c.r[20].w[0] + 24);
countdown_loaded:;
    flt_(c, 20, 26);
    { bool k = !fc_(c);
    if (k) {
    goto group_done;
    }
    }
    c.r[22].d[0] = sext(LW(c.r[20].w[0] + 32));
    { bool k = c.r[22].d[0] == 0;
    if (k) {
    goto new_group;
    }
    }
    c.r[2].d[0] = sext(LW(c.r[22].w[0] + 12));
    { bool k = c.r[2].d[0] != c.r[20].d[0];
    if (k) {
    goto new_group;
    }
    }
    c.r[2].d[0] = sext(LW(c.r[22].w[0] + 16));
    { bool k = c.r[2].d[0] == c.r[17].d[0];
    if (k) {
    goto have_group;
    }
    }
new_group:;
    c.r[4].d[0] = sext(LW(c.r[28].w[0] - 23524));
    c.r[31].d[0] = 0x127924;
    F_00257d10(c); 
    { bool k = c.r[2].d[0] != 0;
    if (k) {
    goto have_group;
    }
    }
    c.r[4].d[0] = sext(LW(c.r[28].w[0] - 23524));
    c.r[31].d[0] = 0x127934;
    F_00257c60(c); 
    c.r[3].d[0] = sext(c.r[2].w[0] + 20);
    c.r[22].d[0] = c.r[2].d[0];
    SW(c.r[2].w[0] + 20, c.r[3].w[0]);
    SW(c.r[3].w[0] + 4, c.r[3].w[0]);
    c.r[4].d[0] = sext(LW(c.r[20].w[0] + 28));
    c.r[3].d[0] = sext(LW(c.r[16].w[0] + 4));
    SW(c.r[2].w[0] + 16, c.r[17].w[0]);
    SW(c.r[3].w[0] + 0, c.r[22].w[0]);
    SW(c.r[16].w[0] + 4, c.r[22].w[0]);
    SW(c.r[2].w[0] + 8, c.r[4].w[0]);
    SW(c.r[22].w[0] + 4, c.r[3].w[0]);
    SW(c.r[22].w[0] + 0, c.r[16].w[0]);
    SW(c.r[2].w[0] + 12, c.r[20].w[0]);
    SW(c.r[20].w[0] + 32, c.r[2].w[0]);
have_group:;
    { bool k = c.r[22].d[0] == 0;
    if (k) {
    goto group_done;
    }
    }
    c.f[2].u = LW(c.r[21].w[0] + 96);
    c.vf[1].q = LQ(c.r[20].w[0] + 48);
    c.vf[2].q = LQ(c.r[20].w[0] + 64);
    c.vf[3].q = LQ(c.r[20].w[0] + 80);
    c.vf[4].q = LQ(c.r[20].w[0] + 96);
    SW(sp + 212, c.f[2].u);
    c.f[3].u = LW(c.r[21].w[0] + 100);
    SW(sp + 216, c.f[3].u);
    c.f[0].u = LW(c.r[21].w[0] + 104);
    SW(sp + 220, c.f[0].u);
    c.f[1].u = LW(c.r[21].w[0] + 112);
    SW(sp + 224, c.f[1].u);
    c.f[2].u = LW(c.r[21].w[0] + 116);
    SW(sp + 228, c.f[2].u);
    c.f[3].u = LW(c.r[21].w[0] + 120);
    SW(sp + 232, c.f[3].u);
    c.r[2].d[0] = sext(sp + 32);
    SW(sp + 236, c.r[2].w[0]);
    SQ(sp + 0, c.vf[1].q);
    SQ(sp + 16, c.vf[2].q);
    SQ(sp + 32, c.vf[3].q);
    SQ(sp + 48, c.vf[4].q);
    c.vf[1].q = LQ(sp + 0);
    c.vf[2].q = LQ(sp + 16);
    c.vf[3].q = LQ(sp + 32);
    c.vf[4].q = LQ(sp + 48);
    SQ(sp + 64, c.vf[1].q);
    lui_f(c, 0, 0x3f800000);
    SQ(sp + 80, c.vf[2].q);
    SQ(sp + 96, c.vf[3].q);
    SW(sp + 240, c.f[0].u);
    SQ(sp + 112, c.vf[4].q);
    SW(sp + 112, 0);
    SW(sp + 116, 0);
    SW(sp + 120, 0);
    SW(sp + 124, c.f[0].u);
    c.r[2].d[0] = (u64)((s64)(s8)LB(c.r[21].w[0] + 28));
    { bool k = c.r[2].d[0] == 0;
    c.r[3].d[0] = 1;
    if (k) {
    goto sheet_done;
    }
    }
    c.r[2].d[0] = (u64)((s64)(s8)LB(c.r[21].w[0] + 25));
    c.r[4].d[0] = (u64)((s64)(s8)LB(c.r[21].w[0] + 26));
    c.r[3].d[0] = sext(c.r[3].w[0] << (c.r[2].w[0] & 31));
    c.r[3].d[0] = sext(c.r[3].w[0] << (c.r[4].w[0] & 31));
    cvt_s_w(c, 0, c.r[3].w[0]);
    SW(sp + 240, c.f[0].u);
sheet_done:;
    c.f[1].u = LW(c.r[21].w[0] + 72);
    fle_(c, 20, 26);
    c.f[0].u = LW(c.r[28].w[0] - 32104);
    c.f[2].u = LW(c.r[21].w[0] + 48);
    fmul_(c, 1, 1, 0);
    SW(sp + 252, c.f[2].u);
    SW(sp + 244, c.f[1].u);
    c.f[3].u = LW(c.r[21].w[0] + 64);
    c.f[2].u = LW(sp + 244);
    SW(sp + 260, c.f[3].u);
    c.f[0].u = LW(c.r[21].w[0] + 56);
    c.f[29].u = LW(c.r[21].w[0] + 80);
    SW(sp + 272, c.f[0].u);
    c.f[1].u = LW(c.r[21].w[0] + 52);
    SW(sp + 256, c.f[1].u);
    c.f[1].u = c.f[2].u ^ 0x80000000u;
    c.f[3].u = LW(c.r[21].w[0] + 68);
    c.f[2].u = LW(sp + 256);
    SW(sp + 264, c.f[3].u);
    c.f[3].u = LW(sp + 252);
    c.f[0].u = LW(c.r[21].w[0] + 84);
    fmul_(c, 2, 2, 3);
    SW(sp + 268, c.f[0].u);
    c.f[3].u = LW(sp + 260);
    SW(sp + 256, c.f[2].u);
    c.f[2].u = LW(sp + 264);
    c.f[0].u = LW(c.r[21].w[0] + 60);
    fmul_(c, 2, 2, 3);
    SW(sp + 276, c.f[0].u);
    c.f[0].u = LW(sp + 268);
    SW(sp + 264, c.f[2].u);
    fmul_(c, 0, 0, 29);
    c.f[2].u = LW(sp + 276);
    c.f[3].u = LW(sp + 272);
    SW(sp + 268, c.f[0].u);
    fmul_(c, 2, 2, 3);
    lui_f(c, 0, 0x3f000000);
    SW(sp + 276, c.f[2].u);
    fmul_(c, 1, 1, 0);
    c.f[27].u = LW(c.r[21].w[0] + 76);
    SW(sp + 248, c.f[1].u);
    fmul_(c, 28, 27, 0);
    c.r[2].d[0] = (u64)((s64)(s8)LB(c.r[21].w[0] + 29));
    SW(sp + 280, c.r[2].w[0]);
    c.r[3].d[0] = (u64)((s64)(s8)LB(c.r[21].w[0] + 24));
    SW(sp + 284, c.r[3].w[0]);
    c.f[0].u = LW(sp + 252);
    c.f[1].u = LW(sp + 256);
    c.f[2].u = LW(sp + 260);
    fsub_(c, 0, 0, 1);
    c.f[3].u = LW(sp + 264);
    c.f[1].u = LW(sp + 276);
    fsub_(c, 2, 2, 3);
    SW(sp + 252, c.f[0].u);
    c.f[0].u = LW(sp + 272);
    c.r[17].d[0] = sext(LW(c.r[20].w[0] + 36));
    SW(sp + 260, c.f[2].u);
    fsub_(c, 0, 0, 1);
    c.f[2].u = LW(sp + 268);
    SW(sp + 272, c.f[0].u);
    { bool k = !fc_(c);
    fsub_(c, 29, 29, 2);
    if (k) {
    goto emitted;
    }
    }
    c.r[2].d[0] = sext(c.r[22].w[0] + 20);
    c.r[19].d[0] = sext(sp + 128);
    SW(sp + 292, c.r[2].w[0]);
    c.r[23].d[0] = sext(sp + 192);
    c.r[3].d[0] = sext(LW(sp + 284));
particle:;
    { bool k = c.r[3].d[0] == 0;
    fsub_(c, 26, 26, 20);
    if (k) {
    goto three_angles;
    }
    }
    c.r[2].d[0] = sext(c.r[17].w[0] << 17);
    c.r[6].d[0] = sext(0x2e0000u);
    c.r[5].d[0] = (u64)(c.r[17].d[0] ^ c.r[2].d[0]);
    c.r[3].d[0] = sext(c.r[5].w[0] >> 13);
    c.r[5].d[0] = (u64)(c.r[5].d[0] ^ c.r[3].d[0]);
    c.r[2].d[0] = sext(c.r[5].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[5].d[0] ^ c.r[2].d[0]);
    c.r[5].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[5].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    { bool k = (s64)c.r[2].d[0] < 0;
    c.r[30].d[0] = sext(c.r[6].w[0] - 15488);
    if (k) {
    goto at_127b9c;
    }
    }
    cvt_s_w(c, 2, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_127bb8;
    }
    }
at_127b9c:;
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_127bb8:;
    lui_f(c, 0, 0x30000000);
    c.r[3].d[0] = sext(c.r[5].w[0] << 17);
    c.r[3].d[0] = (u64)(c.r[5].d[0] ^ c.r[3].d[0]);
    lui_f(c, 1, 0x47800000);
    fmul_(c, 0, 2, 0);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 13);
    c.r[3].d[0] = (u64)(c.r[3].d[0] ^ c.r[2].d[0]);
    c.r[4].d[0] = 360;
    c.r[2].d[0] = sext(c.r[3].w[0] << 5);
    if (c.r[4].d[0] == 0) {
    ps2_break(c, 0x127bec); 
    goto at_127bf0;
    }
at_127bf0:;
    fmul_(c, 0, 0, 27);
    c.r[17].d[0] = (u64)(c.r[3].d[0] ^ c.r[2].d[0]);
    c.r[3].d[0] = sext(c.r[17].w[0] << 1);
    lui_f(c, 3, 0x43b40000);
    c.r[5].d[0] = sext(c.r[3].w[0] >> 1);
    fsub_(c, 0, 0, 28);
    fmul_(c, 0, 0, 1);
    c.r[2].d[0] = cvt_w_s(c, 1, 0);
    opl_div(c, c.r[2].w[0], c.r[4].w[0], 0);
    c.r[2].d[0] = (u64)(c.lo);
    { bool k = (s64)c.r[5].d[0] < 0;
    c.r[18].d[0] = c.r[2].d[0] & 0xffff;
    if (k) {
    goto at_127c40;
    }
    }
    cvt_s_w(c, 1, c.r[5].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_127c5c;
    }
    }
at_127c40:;
    c.r[2].d[0] = c.r[5].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[1].f = ee_add(c.f[1].f, c.f[1].f);
at_127c5c:;
    lui_f(c, 0, 0x30000000);
    c.r[2].d[0] = 360;
    lui_f(c, 2, 0x43340000);
    if (c.r[2].d[0] == 0) {
    ps2_break(c, 0x127c74); 
    goto at_127c78;
    }
at_127c78:;
    fmul_(c, 0, 1, 0);
    lui_f(c, 1, 0x47800000);
    fmul_(c, 0, 0, 3);
    fsub_(c, 0, 0, 2);
    fmul_(c, 0, 0, 1);
    c.r[16].d[0] = cvt_w_s(c, 1, 0);
    opl_div(c, c.r[16].w[0], c.r[2].w[0], 0);
    c.r[16].d[0] = (u64)(c.lo);
    c.r[16].d[0] = c.r[16].d[0] & 0xffff;
    c.r[4].d[0] = c.r[16].d[0];
    c.r[31].d[0] = 0x127cb4;
    F_0025a610(c); 
    SW(sp + 192, c.f[0].u);
    c.r[4].d[0] = c.r[16].d[0];
    c.r[31].d[0] = 0x127cc0;
    F_0025a540(c); 
    SW(sp + 196, c.f[0].u);
    c.r[5].d[0] = c.r[30].d[0];
    c.r[6].d[0] = c.r[18].d[0];
    SW(sp + 200, 0);
    c.r[4].d[0] = c.r[19].d[0];
    c.r[31].d[0] = 0x127cd8;
    F_0011b950(c); 
    c.r[4].d[0] = c.r[23].d[0];
    c.r[5].d[0] = c.r[19].d[0];
    c.r[6].d[0] = c.r[23].d[0];
    c.r[31].d[0] = 0x127ce8;
    F_0011b2c0(c); 
    c.r[4].d[0] = c.r[23].d[0];
    c.r[5].d[0] = sext(sp + 64);
    c.r[6].d[0] = c.r[23].d[0];
    goto direction;
three_angles:;
    c.r[2].d[0] = sext(c.r[17].w[0] << 17);
    c.r[3].d[0] = sext(0x2e0000u);
    c.r[6].d[0] = (u64)(c.r[17].d[0] ^ c.r[2].d[0]);
    c.r[5].d[0] = sext(c.r[3].w[0] - 15488);
    c.r[3].d[0] = sext(c.r[6].w[0] >> 13);
    c.r[6].d[0] = (u64)(c.r[6].d[0] ^ c.r[3].d[0]);
    c.r[2].d[0] = sext(c.r[6].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[6].d[0] ^ c.r[2].d[0]);
    c.r[6].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[6].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    if ((s64)c.r[2].d[0] < 0) {
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    goto at_127d40;
    }
    cvt_s_w(c, 2, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_127d58;
    }
    }
at_127d40:;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_127d58:;
    lui_f(c, 0, 0x30000000);
    c.r[2].d[0] = sext(c.r[6].w[0] << 17);
    c.r[8].d[0] = (u64)(c.r[6].d[0] ^ c.r[2].d[0]);
    lui_f(c, 1, 0x47800000);
    fmul_(c, 0, 2, 0);
    c.r[3].d[0] = sext(c.r[8].w[0] >> 13);
    c.r[8].d[0] = (u64)(c.r[8].d[0] ^ c.r[3].d[0]);
    c.r[4].d[0] = 360;
    c.r[2].d[0] = sext(c.r[8].w[0] << 5);
    if (c.r[4].d[0] == 0) {
    ps2_break(c, 0x127d8c); 
    goto at_127d90;
    }
at_127d90:;
    fmul_(c, 0, 0, 27);
    c.r[17].d[0] = (u64)(c.r[8].d[0] ^ c.r[2].d[0]);
    c.r[8].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[8].w[0] << 1);
    fsub_(c, 0, 0, 28);
    c.r[7].d[0] = sext(c.r[3].w[0] >> 1);
    fmul_(c, 0, 0, 1);
    c.r[2].d[0] = cvt_w_s(c, 1, 0);
    opl_div(c, c.r[2].w[0], c.r[4].w[0], 0);
    c.r[2].d[0] = (u64)(c.lo);
    { bool k = (s64)c.r[7].d[0] < 0;
    c.r[6].d[0] = c.r[2].d[0] & 0xffff;
    if (k) {
    goto at_127ddc;
    }
    }
    cvt_s_w(c, 2, c.r[7].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_127df8;
    }
    }
at_127ddc:;
    c.r[2].d[0] = c.r[7].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_127df8:;
    lui_f(c, 0, 0x30000000);
    c.r[2].d[0] = sext(c.r[8].w[0] << 17);
    c.r[2].d[0] = (u64)(c.r[8].d[0] ^ c.r[2].d[0]);
    lui_f(c, 1, 0x47800000);
    fmul_(c, 0, 2, 0);
    c.r[3].d[0] = sext(c.r[2].w[0] >> 13);
    c.r[2].d[0] = (u64)(c.r[2].d[0] ^ c.r[3].d[0]);
    c.r[4].d[0] = 360;
    c.r[3].d[0] = sext(c.r[2].w[0] << 5);
    if (c.r[4].d[0] == 0) {
    ps2_break(c, 0x127e2c); 
    goto at_127e30;
    }
at_127e30:;
    fmul_(c, 0, 0, 27);
    c.r[17].d[0] = (u64)(c.r[2].d[0] ^ c.r[3].d[0]);
    c.r[3].d[0] = sext(c.r[17].w[0] << 1);
    c.r[7].d[0] = sext(c.r[3].w[0] >> 1);
    fsub_(c, 0, 0, 28);
    fmul_(c, 0, 0, 1);
    c.r[2].d[0] = cvt_w_s(c, 1, 0);
    opl_div(c, c.r[2].w[0], c.r[4].w[0], 0);
    c.r[2].d[0] = (u64)(c.lo);
    { bool k = (s64)c.r[7].d[0] < 0;
    c.r[18].d[0] = c.r[2].d[0] & 0xffff;
    if (k) {
    goto at_127e78;
    }
    }
    cvt_s_w(c, 2, c.r[7].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_127e94;
    }
    }
at_127e78:;
    c.r[2].d[0] = c.r[7].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_127e94:;
    lui_f(c, 0, 0x30000000);
    c.r[2].d[0] = 360;
    lui_f(c, 1, 0x47800000);
    if (c.r[2].d[0] == 0) {
    ps2_break(c, 0x127eac); 
    goto at_127eb0;
    }
at_127eb0:;
    fmul_(c, 0, 2, 0);
    c.r[4].d[0] = c.r[19].d[0];
    fmul_(c, 0, 0, 27);
    fsub_(c, 0, 0, 28);
    fmul_(c, 0, 0, 1);
    c.r[16].d[0] = cvt_w_s(c, 1, 0);
    opl_div(c, c.r[16].w[0], c.r[2].w[0], 0);
    c.r[16].d[0] = (u64)(c.lo);
    c.r[16].d[0] = c.r[16].d[0] & 0xffff;
    c.r[31].d[0] = 0x127ee0;
    F_0011b888(c); 
    c.r[6].d[0] = c.r[18].d[0];
    c.r[4].d[0] = c.r[19].d[0];
    c.r[5].d[0] = c.r[19].d[0];
    c.r[31].d[0] = 0x127ef0;
    F_0011b950(c); 
    c.r[6].d[0] = c.r[16].d[0];
    c.r[4].d[0] = c.r[19].d[0];
    c.r[5].d[0] = c.r[19].d[0];
    c.r[31].d[0] = 0x127f00;
    F_0011ba18(c); 
    c.r[6].d[0] = sext(LW(sp + 236));
    c.r[4].d[0] = c.r[23].d[0];
    c.r[5].d[0] = c.r[19].d[0];
direction:;
    c.r[31].d[0] = 0x127f14;
    F_0011b2c0(c); 
    c.f[24].u = LW(sp + 192);
    c.f[25].u = LW(sp + 196);
    c.r[2].d[0] = sext(c.r[17].w[0] << 17);
    c.r[4].d[0] = (u64)(c.r[17].d[0] ^ c.r[2].d[0]);
    c.r[3].d[0] = sext(c.r[4].w[0] >> 13);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[3].d[0]);
    c.r[2].d[0] = sext(c.r[4].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.r[4].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[4].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    { bool k = (s64)c.r[2].d[0] < 0;
    c.f[23].u = LW(sp + 200);
    if (k) {
    goto at_127f5c;
    }
    }
    cvt_s_w(c, 2, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_127f78;
    }
    }
at_127f5c:;
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_127f78:;
    lui_f(c, 0, 0x30000000);
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
    lui_f(c, 1, 0x3f000000);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    fmul_(c, 0, 2, 0);
    c.r[2].d[0] = sext(c.r[4].w[0] >> 13);
    c.f[2].u = LW(sp + 224);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.f[3].u = LW(sp + 212);
    c.r[3].d[0] = sext(c.r[4].w[0] << 5);
    fmul_(c, 1, 2, 1);
    c.r[17].d[0] = (u64)(c.r[4].d[0] ^ c.r[3].d[0]);
    fmul_(c, 0, 0, 2);
    c.r[4].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[4].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    fsub_(c, 0, 0, 1);
    c.f[0].f = ee_add(c.f[3].f, c.f[0].f);
    { bool k = (s64)c.r[2].d[0] < 0;
    SW(sp + 128, c.f[0].u);
    if (k) {
    goto at_127fe4;
    }
    }
    cvt_s_w(c, 2, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_128000;
    }
    }
at_127fe4:;
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_128000:;
    lui_f(c, 0, 0x30000000);
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
    lui_f(c, 1, 0x3f000000);
    c.r[16].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    fmul_(c, 0, 2, 0);
    c.r[2].d[0] = sext(c.r[16].w[0] >> 13);
    c.f[2].u = LW(sp + 228);
    c.r[16].d[0] = (u64)(c.r[16].d[0] ^ c.r[2].d[0]);
    c.f[3].u = LW(sp + 216);
    c.r[3].d[0] = sext(c.r[16].w[0] << 5);
    fmul_(c, 1, 2, 1);
    c.r[17].d[0] = (u64)(c.r[16].d[0] ^ c.r[3].d[0]);
    fmul_(c, 0, 0, 2);
    c.r[16].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[16].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    fsub_(c, 0, 0, 1);
    c.f[0].f = ee_add(c.f[3].f, c.f[0].f);
    { bool k = (s64)c.r[2].d[0] < 0;
    SW(sp + 132, c.f[0].u);
    if (k) {
    goto at_12806c;
    }
    }
    cvt_s_w(c, 2, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_128088;
    }
    }
at_12806c:;
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_128088:;
    lui_f(c, 0, 0x30000000);
    c.r[4].d[0] = c.r[19].d[0];
    c.f[3].u = LW(sp + 232);
    c.r[5].d[0] = c.r[29].d[0];
    fmul_(c, 0, 2, 0);
    lui_f(c, 1, 0x3f000000);
    lui_f(c, 2, 0x3f800000);
    c.r[6].d[0] = c.r[19].d[0];
    fmul_(c, 1, 3, 1);
    fmul_(c, 0, 0, 3);
    SW(sp + 140, c.f[2].u);
    fsub_(c, 0, 0, 1);
    c.f[1].u = LW(sp + 220);
    c.f[0].f = ee_add(c.f[1].f, c.f[0].f);
    SW(sp + 136, c.f[0].u);
    c.r[31].d[0] = 0x1280d4;
    F_0011b2c0(c); 
    c.r[2].d[0] = sext(c.r[16].w[0] << 17);
    c.f[2].u = LW(sp + 128);
    c.r[4].d[0] = (u64)(c.r[16].d[0] ^ c.r[2].d[0]);
    c.f[31].u = LW(sp + 132);
    c.r[2].d[0] = sext(c.r[4].w[0] >> 13);
    SW(sp + 288, c.f[2].u);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.r[3].d[0] = sext(c.r[4].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[4].d[0] ^ c.r[3].d[0]);
    c.r[4].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[4].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    { bool k = (s64)c.r[2].d[0] < 0;
    c.f[30].u = LW(sp + 136);
    if (k) {
    goto at_128120;
    }
    }
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
    goto at_128140;
at_128120:;
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[1].f = ee_add(c.f[1].f, c.f[1].f);
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
at_128140:;
    lui_f(c, 0, 0x30000000);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.f[3].u = LW(sp + 240);
    c.r[3].d[0] = sext(c.r[4].w[0] >> 13);
    fmul_(c, 0, 1, 0);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[3].d[0]);
    c.r[2].d[0] = sext(c.r[4].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    fmul_(c, 0, 0, 3);
    c.r[2].d[0] = cvt_w_s(c, 1, 0);
    c.r[4].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[4].w[0] << 1);
    c.r[18].d[0] = c.r[2].d[0] & 0xff;
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    if ((s64)c.r[2].d[0] < 0) {
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    goto at_1281a0;
    }
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
    goto at_1281bc;
at_1281a0:;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[1].f = ee_add(c.f[1].f, c.f[1].f);
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
at_1281bc:;
    lui_f(c, 0, 0x30000000);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.f[2].u = LW(sp + 272);
    fmul_(c, 0, 1, 0);
    c.r[2].d[0] = sext(c.r[4].w[0] >> 13);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.f[1].u = LW(sp + 276);
    c.r[3].d[0] = sext(c.r[4].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[4].d[0] ^ c.r[3].d[0]);
    fmul_(c, 0, 0, 1);
    c.r[4].d[0] = c.r[17].d[0];
    c.r[3].d[0] = sext(c.r[4].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    { bool k = (s64)c.r[2].d[0] < 0;
    c.f[22].f = ee_add(c.f[2].f, c.f[0].f);
    if (k) {
    goto at_128210;
    }
    }
    cvt_s_w(c, 1, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_12822c;
    }
    }
at_128210:;
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[1].f = ee_add(c.f[1].f, c.f[1].f);
at_12822c:;
    lui_f(c, 0, 0x30000000);
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.f[3].u = LW(sp + 244);
    fmul_(c, 0, 1, 0);
    c.r[2].d[0] = sext(c.r[4].w[0] >> 13);
    c.r[4].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.f[1].u = LW(sp + 248);
    c.r[3].d[0] = sext(c.r[4].w[0] << 5);
    fmul_(c, 0, 0, 3);
    c.r[17].d[0] = (u64)(c.r[4].d[0] ^ c.r[3].d[0]);
    c.r[3].d[0] = sext(c.r[17].w[0] << 1);
    c.r[4].d[0] = c.r[17].d[0];
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    { bool k = (s64)c.r[2].d[0] < 0;
    c.f[6].f = ee_add(c.f[1].f, c.f[0].f);
    if (k) {
    goto at_128284;
    }
    }
    cvt_s_w(c, 1, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_1282a0;
    }
    }
at_128284:;
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[1].f = ee_add(c.f[1].f, c.f[1].f);
at_1282a0:;
    lui_f(c, 0, 0x30000000);
    c.f[2].u = LW(sp + 264);
    fmul_(c, 0, 1, 0);
    c.f[3].u = LW(sp + 260);
    c.f[21].u = 0;
    fmul_(c, 0, 0, 2);
    feq_(c, 29, 21);
    { bool k = fc_(c);
    c.f[20].f = ee_add(c.f[3].f, c.f[0].f);
    if (k) {
    goto placed;
    }
    }
    c.r[2].d[0] = sext(c.r[4].w[0] << 17);
    c.r[2].d[0] = (u64)(c.r[4].d[0] ^ c.r[2].d[0]);
    c.r[3].d[0] = sext(c.r[2].w[0] >> 13);
    c.r[2].d[0] = (u64)(c.r[2].d[0] ^ c.r[3].d[0]);
    c.r[4].d[0] = sext(c.r[2].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[2].d[0] ^ c.r[4].d[0]);
    c.r[3].d[0] = sext(c.r[17].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    if ((s64)c.r[2].d[0] < 0) {
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    goto at_128308;
    }
    cvt_s_w(c, 1, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_128320;
    }
    }
at_128308:;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 1, c.r[2].w[0]);
    c.f[1].f = ee_add(c.f[1].f, c.f[1].f);
at_128320:;
    lui_f(c, 0, 0x30000000);
    c.f[3].u = LW(sp + 268);
    fmul_(c, 0, 1, 0);
    c.r[2].d[0] = (u64)((s64)(s8)LB(c.r[21].w[0] + 30));
    c.f[2].u = 0;
    lui_f(c, 1, 0x3f800000);
    fmul_(c, 0, 0, 3);
    c.f[0].f = ee_add(c.f[29].f, c.f[0].f);
    FPL_max_s(c, c.f[0], c.f[0], c.f[2]);
    FPL_min_s(c, c.f[21], c.f[1], c.f[0]);
    { bool k = c.r[2].d[0] != 0;
    if (k) {
    goto placed;
    }
    }
    c.f[3].u = LW(c.r[20].w[0] + 112);
    fmul_(c, 5, 20, 23);
    c.f[2].u = LW(c.r[20].w[0] + 116);
    fmul_(c, 4, 20, 24);
    c.f[0].u = LW(c.r[20].w[0] + 120);
    fmul_(c, 3, 21, 3);
    fmul_(c, 1, 20, 25);
    fmul_(c, 0, 21, 0);
    fmul_(c, 2, 21, 2);
    c.f[4].f = ee_add(c.f[4].f, c.f[3].f);
    c.f[5].f = ee_add(c.f[5].f, c.f[0].f);
    c.f[1].f = ee_add(c.f[1].f, c.f[2].f);
    SW(sp + 144, c.f[4].u);
    SW(sp + 152, c.f[5].u);
    SW(sp + 148, c.f[1].u);
    c.vf[3].q = LQ(sp + 144);
    VU_vmul(c, vop(0xe, 3, 3, 2));
    VU_vaddy(c, vop(0x8, 2, 2, 1, 1));
    VU_vaddz(c, vop(0x8, 2, 1, 1, 2));
    c.r[2].q = c.vf[1].q;
    c.f[0].u = c.r[2].w[0];
    FPL_sqrt_s(c, c.f[20], c.f[0], c.f[0]);
    VU_vrsqrt(c, vop(0x3, 1, 0, 14));
    VU_vwaitq(c, vop(0x0, 0, 0, 14));
    VU_vaddq(c, vop(0x8, 0, 0, 1));
    VU_vnop(c, vop(0x0, 0, 0, 11));
    VU_vnop(c, vop(0x0, 0, 0, 11));
    VU_vmulx(c, vop(0xf, 1, 3, 3, 0));
    SQ(sp + 144, c.vf[3].q);
    c.f[24].u = LW(sp + 144);
    c.f[25].u = LW(sp + 148);
    c.f[23].u = LW(sp + 152);
placed:;
    c.r[2].d[0] = cvt_w_s(c, 0, 6);
    c.r[3].d[0] = sext(LW(sp + 280));
    { bool k = c.r[3].d[0] == 0;
    c.r[16].d[0] = c.r[2].d[0] & 0xfffe;
    if (k) {
    goto frame_picked;
    }
    }
    c.r[2].d[0] = c.r[17].d[0] & 0x1;
    c.r[16].d[0] = (u64)(c.r[16].d[0] | c.r[2].d[0]);
frame_picked:;
    lui_f(c, 0, 0x42700000);
    flt_(c, 0, 22);
    if (fc_(c)) {
    c.f[22].u = c.f[0].u;
    goto at_12841c;
    }
at_12841c:;
    c.r[2].d[0] = sext(LW(c.r[20].w[0] + 40));
    { bool k = c.r[2].d[0] != 0;
    c.r[2].d[0] = sext(c.r[17].w[0] << 17);
    if (k) {
    goto no_particle;
    }
    }
    c.r[4].d[0] = sext(LW(c.r[28].w[0] - 23528));
    c.r[31].d[0] = 0x128430;
    F_00257d10(c); 
    { bool k = c.r[2].d[0] != 0;
    c.r[2].d[0] = sext(c.r[17].w[0] << 17);
    if (k) {
    goto no_particle;
    }
    }
    c.r[4].d[0] = sext(LW(c.r[28].w[0] - 23528));
    c.r[31].d[0] = 0x128440;
    F_00257c60(c); 
    lui_f(c, 4, 0x42fe0000);
    cvt_s_w(c, 5, c.r[16].w[0]);
    lui_f(c, 0, 0x437f0000);
    fmul_(c, 1, 23, 4);
    SB(c.r[2].w[0] + 31, (u8)c.r[18].w[0]);
    c.r[6].d[0] = cvt_w_s(c, 2, 1);
    fmul_(c, 3, 24, 4);
    fmul_(c, 0, 21, 0);
    SB(c.r[2].w[0] + 30, (u8)c.r[6].w[0]);
    c.r[4].d[0] = cvt_w_s(c, 1, 0);
    fmul_(c, 4, 25, 4);
    c.r[3].d[0] = cvt_w_s(c, 0, 3);
    c.r[5].d[0] = cvt_w_s(c, 1, 4);
    SB(c.r[2].w[0] + 14, (u8)c.r[4].w[0]);
    c.r[7].d[0] = cvt_w_s(c, 0, 5);
    SB(c.r[2].w[0] + 28, (u8)c.r[3].w[0]);
    SB(c.r[2].w[0] + 29, (u8)c.r[5].w[0]);
    lui_f(c, 2, 0x43000000);
    c.r[6].d[0] = sext(LW(sp + 292));
    lui_f(c, 1, 0x44800000);
    fmul_(c, 2, 20, 2);
    c.r[5].d[0] = sext(LW(c.r[6].w[0] + 4));
    c.f[0].u = LW(c.r[28].w[0] - 32100);
    fmul_(c, 1, 22, 1);
    FPL_min_s(c, c.f[0], c.f[0], c.f[2]);
    SW(c.r[5].w[0] + 0, c.r[2].w[0]);
    c.r[4].d[0] = cvt_w_s(c, 3, 0);
    c.r[3].d[0] = cvt_w_s(c, 2, 1);
    SW(c.r[6].w[0] + 4, c.r[2].w[0]);
    SH(c.r[2].w[0] + 8, (u16)c.r[3].w[0]);
    SH(c.r[2].w[0] + 10, (u16)c.r[7].w[0]);
    SH(c.r[2].w[0] + 12, (u16)c.r[4].w[0]);
    c.f[0].u = LW(sp + 288);
    SW(c.r[2].w[0] + 20, c.f[31].u);
    SW(c.r[2].w[0] + 16, c.f[0].u);
    SW(c.r[2].w[0] + 24, c.f[30].u);
    SW(c.r[2].w[0] + 4, c.r[5].w[0]);
    SW(c.r[2].w[0] + 0, c.r[6].w[0]);
    c.r[2].d[0] = sext(c.r[17].w[0] << 17);
no_particle:;
    c.r[2].d[0] = (u64)(c.r[17].d[0] ^ c.r[2].d[0]);
    c.r[3].d[0] = sext(c.r[2].w[0] >> 13);
    c.r[2].d[0] = (u64)(c.r[2].d[0] ^ c.r[3].d[0]);
    c.r[4].d[0] = sext(c.r[2].w[0] << 5);
    c.r[17].d[0] = (u64)(c.r[2].d[0] ^ c.r[4].d[0]);
    c.r[3].d[0] = sext(c.r[17].w[0] << 1);
    c.r[2].d[0] = sext(c.r[3].w[0] >> 1);
    if ((s64)c.r[2].d[0] < 0) {
    c.r[2].d[0] = c.r[2].d[0] & 0x1;
    goto at_128564;
    }
    cvt_s_w(c, 2, c.r[2].w[0]);
    { bool k = c.r[0].d[0] == 0;
    if (k) {
    goto at_12857c;
    }
    }
at_128564:;
    c.r[3].d[0] = sext(c.r[3].w[0] >> 2);
    c.r[2].d[0] = (u64)(c.r[2].d[0] | c.r[3].d[0]);
    cvt_s_w(c, 2, c.r[2].w[0]);
    c.f[2].f = ee_add(c.f[2].f, c.f[2].f);
at_12857c:;
    lui_f(c, 0, 0x30000000);
    c.f[3].u = LW(sp + 256);
    fmul_(c, 0, 2, 0);
    lui_f(c, 1, 0x3f800000);
    lui_f(c, 2, 0x43700000);
    fmul_(c, 0, 0, 3);
    c.f[3].u = LW(sp + 252);
    c.f[0].f = ee_add(c.f[3].f, c.f[0].f);
    c.f[20].f = ee_div(c.f[1].f, c.f[0].f);
    flt_(c, 2, 20);
    if (fc_(c)) {
    c.f[20].u = c.f[2].u;
    goto at_1285c0;
    }
at_1285c0:;
    c.f[0].u = 0;
    flt_(c, 20, 0);
    if (fc_(c)) {
    c.f[20].u = c.f[0].u;
    goto at_1285d8;
    }
at_1285d8:;
    fle_(c, 20, 26);
    { bool k = fc_(c);
    c.r[3].d[0] = sext(LW(sp + 284));
    if (k) {
    if (g_irq_pending) { ps2_take_interrupts(c);  }
    goto particle;
    }
    }
    SW(c.r[20].w[0] + 36, c.r[17].w[0]);
    goto at_1285fc;
emitted:;
    c.r[2].d[0] = sext(c.r[22].w[0] + 20);
    SW(sp + 292, c.r[2].w[0]);
    SW(c.r[20].w[0] + 36, c.r[17].w[0]);
at_1285fc:;
    c.r[2].d[0] = sext(LW(c.r[22].w[0] + 20));
    c.r[3].d[0] = sext(LW(sp + 292));
    { bool k = c.r[2].d[0] != c.r[3].d[0];
    c.r[4].d[0] = c.r[22].d[0];
    if (k) {
    goto group_done;
    }
    }
    c.r[3].d[0] = sext(LW(c.r[22].w[0] + 0));
    c.r[2].d[0] = sext(LW(c.r[22].w[0] + 4));
    c.r[5].d[0] = 3;
    SW(c.r[2].w[0] + 0, c.r[3].w[0]);
    SW(c.r[3].w[0] + 4, c.r[2].w[0]);
    c.r[31].d[0] = 0x128624;
    F_0012a258(c); 
group_done:;
    c.f[0].u = 0;
    c.f[1].u = LW(sp + 208);
    fle_(c, 0, 1);
    if (fc_(c)) {
    fsub_(c, 0, 20, 26);
    goto at_12863c;
    }
at_12863c:;
    SW(c.r[20].w[0] + 24, c.f[0].u);
no_data:;
    c.r[31].d[0] = LD(sp + 448);
epilogue:;
    c.r[30].d[0] = LD(sp + 432);
    c.r[23].d[0] = LD(sp + 416);
    c.r[22].d[0] = LD(sp + 400);
    c.r[21].d[0] = LD(sp + 384);
    c.r[20].d[0] = LD(sp + 368);
    c.r[19].d[0] = LD(sp + 352);
    c.r[18].d[0] = LD(sp + 336);
    c.r[17].d[0] = LD(sp + 320);
    c.r[16].d[0] = LD(sp + 304);
    c.f[31].u = LW(sp + 552);
    c.f[30].u = LW(sp + 544);
    c.f[29].u = LW(sp + 536);
    c.f[28].u = LW(sp + 528);
    c.f[27].u = LW(sp + 520);
    c.f[26].u = LW(sp + 512);
    c.f[25].u = LW(sp + 504);
    c.f[24].u = LW(sp + 496);
    c.f[23].u = LW(sp + 488);
    c.f[22].u = LW(sp + 480);
    c.f[21].u = LW(sp + 472);
    c.f[20].u = LW(sp + 464);
    c.r[29].d[0] = sext(sp + 560);
}



const bool g_native = [] {
    const char *e = getenv("HP2_NATIVECODE");
    return !(e && e[0] == '0');
}();
const bool g_check = getenv("HP2_HOTCHECK") != nullptr;

// HP2_HOTCHECK: the native function, then the generated one from the same state; the memory it writes and every register compared
struct Span {
    u32 addr, size;
};

bool same_regs(const Ctx &a, const Ctx &b)
{
    return !memcmp(a.r, b.r, sizeof a.r) && a.hi == b.hi && a.lo == b.lo && !memcmp(a.f, b.f, sizeof a.f) && a.fcr31 == b.fcr31 &&
           !memcmp(a.vf, b.vf, sizeof a.vf) && !memcmp(&a.vacc, &b.vacc, sizeof a.vacc) && !memcmp(a.vi, b.vi, sizeof a.vi);
}

template <int Id>
void check(Ctx &c, void (*orig)(Ctx &), void (*mine)(Ctx &), const char *name, const Span *spans, int nspans)
{
    static u64 calls, differs;  // for each function (Id)
    u8 before[4][64], native[4][64];
    for (int i = 0; i < nspans; i++) memcpy(before[i], host(spans[i].addr), spans[i].size);
    // an interrupt taken by one run would be undone with the memory and the other run would not see it: both run without, it is
    // taken after
    const bool held = g_irq_hold;
    g_irq_hold = true;
    const Ctx start = c;
    mine(c);
    const Ctx after = c;
    for (int i = 0; i < nspans; i++) {
        memcpy(native[i], host(spans[i].addr), spans[i].size);
        memcpy(host(spans[i].addr), before[i], spans[i].size);
    }
    c = start;
    orig(c);
    g_irq_hold = held;
    bool same = same_regs(c, after);
    for (int i = 0; i < nspans; i++) same = same && !memcmp(native[i], host(spans[i].addr), spans[i].size);
    if (!same && differs++ < 20) fprintf(stderr, "hotcheck: %s differs (call %llu)\n", name, (unsigned long long)calls);
    if (++calls % 1000000 == 0)
        fprintf(stderr, "hotcheck: %s %llu calls, %llu differ\n", name, (unsigned long long)calls, (unsigned long long)differs);
}

// HP2_HOTCHECK for the functions that call others, whose callees write memory of their own: on one call in 64 the PS2's 32 MB and the
// scratchpad are kept, the native function runs, what it leaves is kept, everything is put back and the generated one runs from the same
// state; all of memory and every register compared (the other calls run the native function alone)
template <int Id>
void check_full(Ctx &c, void (*orig)(Ctx &), void (*mine)(Ctx &), const char *name)
{
    static u64 calls, checked, differs;
    if (calls++ % 64) return mine(c);
    const size_t ram = 0x2000000, spr = 0x4000;
    static std::vector<u8> before(ram + spr), native(ram + spr);
    const bool held = g_irq_hold;  // as in check: interrupts wait for both runs
    g_irq_hold = true;
    memcpy(before.data(), g_ram, ram), memcpy(before.data() + ram, g_spr, spr);
    const Ctx start = c;
    mine(c);
    const Ctx after = c;
    memcpy(native.data(), g_ram, ram), memcpy(native.data() + ram, g_spr, spr);
    memcpy(g_ram, before.data(), ram), memcpy(g_spr, before.data() + ram, spr);
    c = start;
    orig(c);
    g_irq_hold = held;
    const bool same = same_regs(c, after) && !memcmp(native.data(), g_ram, ram) && !memcmp(native.data() + ram, g_spr, spr);
    if (!same && differs++ < 20) fprintf(stderr, "hotcheck: %s differs (call %llu)\n", name, (unsigned long long)calls);
    if (++checked % 10000 == 0)
        fprintf(stderr, "hotcheck: %s %llu checked, %llu differ\n", name, (unsigned long long)checked, (unsigned long long)differs);
}

}  // namespace

// for the stand (tools/recomp/native_stand.cpp)
void native_RigidBody_ApplyForce(Ctx &c) { RigidBody_ApplyForce(c); }

void HOOK_ApplyForce__9RigidBodyP8bVector3T1(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) {
        orig(c);
        return;
    }
    if (g_irq_pending) ps2_take_interrupts(c);
    if (g_check) {
        const u32 self = c.r[4].w[0], sp = c.r[29].w[0] - 32;
        const Span spans[] = {{self + kForceAccumulator, 32}, {sp, 32}};
        check<0>(c, orig, RigidBody_ApplyForce, "RigidBody::ApplyForce", spans, 2);
        return;
    }
    RigidBody_ApplyForce(c);
}

void native_Wheel_ModifyGroundForce(Ctx &c) { Wheel_ModifyGroundForce(c); }
void native_DriveTarget_RecalculateLength(Ctx &c) { DriveTarget_RecalculateLength(c); }
void native_bSin_angle(Ctx &c) { bSin_angle(c); }
void native_bSin_radians(Ctx &c) { bSin_radians(c); }
void native_bATan(Ctx &c) { bATan(c); }
void native_fInvertMatrix(Ctx &c) { fInvertMatrix(c); }

void HOOK_ModifyGroundForce__5WheelP8bVector2(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    if (g_check) {
        const Span spans[] = {{c.r[4].w[0] + kWheelGroundForce, 4}};
        return check<1>(c, orig, Wheel_ModifyGroundForce, "Wheel::ModifyGroundForce", spans, 1);
    }
    Wheel_ModifyGroundForce(c);
}

void HOOK_RecalculateLength__11DriveTarget(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    if (g_check) {
        const Span spans[] = {{c.r[4].w[0] + kDriveTargetLength, 4}};
        return check<2>(c, orig, DriveTarget_RecalculateLength, "DriveTarget::RecalculateLength", spans, 1);
    }
    DriveTarget_RecalculateLength(c);
}

void HOOK_bSin__FUs(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    if (g_check) return check<3>(c, orig, bSin_angle, "bSin(bAngle)", nullptr, 0);
    bSin_angle(c);
}

void HOOK_bSin__Ff(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    if (g_check) {
        const Span spans[] = {{c.r[29].w[0] - 16, 8}};
        return check<4>(c, orig, bSin_radians, "bSin(float)", spans, 1);
    }
    bSin_radians(c);
}

void HOOK_bATan__Fff(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    if (g_check) {
        const Span spans[] = {{c.r[29].w[0] - 48, 48}};
        return check<5>(c, orig, bATan, "bATan", spans, 1);
    }
    bATan(c);
}

void HOOK_fInvertMatrix__FP8bMatrix4T0(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    if (g_check) {
        const Span spans[] = {{c.r[4].w[0], 64}, {c.r[29].w[0] - 48, 48}};
        return check<6>(c, orig, fInvertMatrix, "fInvertMatrix", spans, 2);
    }
    fInvertMatrix(c);
}

void native_Integrable_IntegrateEuler(Ctx &c) { Integrable_IntegrateEuler(c); }
void native_PhysicsSystem_IntegrateEuler(Ctx &c) { PhysicsSystem_IntegrateEuler(c); }
void native_Mellovator_GetGroundHeightAndWheelPos(Ctx &c) { Mellovator_GetGroundHeightAndWheelPos(c); }
void native_Mellovator_GetDerivative(Ctx &c) { Mellovator_GetDerivative(c); }
void native_Mellovator_ComputeAuxiliaries(Ctx &c) { Mellovator_ComputeAuxiliaries(c); }
void native_Mellovator_ComputeSuspensionForces(Ctx &c) { Mellovator_ComputeSuspensionForces(c); }
void native_Mellovator_ResolveForces(Ctx &c) { Mellovator_ResolveForces(c); }
void native_TopologyCoordinate_GetElevation(Ctx &c) { TopologyCoordinate_GetElevation(c); }
void native_Wheel_GuessGroundForce(Ctx &c) { Wheel_GuessGroundForce(c); }
void native_PhysicsCar_IterateForces(Ctx &c) { PhysicsCar_IterateForces(c); }
void native_VCVoronoiClip_ClipPlanes(Ctx &c) { VCVoronoiClip_ClipPlanes(c); }
void native_VCWitness_CheckVertexVertex(Ctx &c) { VCWitness_CheckVertexVertex(c); }
void native_VCWitness_CheckVertexEdge(Ctx &c) { VCWitness_CheckVertexEdge(c); }
void native_VCWitness_CheckVertexFace(Ctx &c) { VCWitness_CheckVertexFace(c); }
void native_AcidEffectSystem_DoTimeStep(Ctx &c) { AcidEffectSystem_DoTimeStep(c); }
void native_AcidEffectSystem_RenderEffects(Ctx &c) { AcidEffectSystem_RenderEffects(c); }
void native_AcidEffectSystem_TriggerEmitter(Ctx &c) { AcidEffectSystem_TriggerEmitter(c); }

// the Mellovator's step, the integrators and the track's height: each calls others (virtual ones among them), HP2_HOTCHECK compares all
// of memory
#define NATIVE_HOOK(hook, fn, id, name)                       \
    void hook(Ctx &c, void (*orig)(Ctx &))                    \
    {                                                         \
        if (!g_native) return orig(c);                        \
        if (g_irq_pending) ps2_take_interrupts(c);            \
        if (g_check) return check_full<id>(c, orig, fn, name); \
        fn(c);                                                \
    }
NATIVE_HOOK(HOOK_IntegrateEuler__10Integrablef, Integrable_IntegrateEuler, 7, "Integrable::IntegrateEuler")
NATIVE_HOOK(HOOK_IntegrateEuler__13PhysicsSystemf, PhysicsSystem_IntegrateEuler, 8, "PhysicsSystem::IntegrateEuler")
NATIVE_HOOK(HOOK_GetGroundHeightAndWheelPos__10MellovatorP8bVector3Pf, Mellovator_GetGroundHeightAndWheelPos, 9,
            "Mellovator::GetGroundHeightAndWheelPos")
NATIVE_HOOK(HOOK_GetDerivative__10MellovatorPf, Mellovator_GetDerivative, 10, "Mellovator::GetDerivative")
NATIVE_HOOK(HOOK_ComputeAuxiliaries__10Mellovator, Mellovator_ComputeAuxiliaries, 11, "Mellovator::ComputeAuxiliaries")
NATIVE_HOOK(HOOK_ComputeSuspensionForces__10Mellovator, Mellovator_ComputeSuspensionForces, 12, "Mellovator::ComputeSuspensionForces")
NATIVE_HOOK(HOOK_ResolveForces__10Mellovator, Mellovator_ResolveForces, 13, "Mellovator::ResolveForces")
NATIVE_HOOK(HOOK_GetElevation__18TopologyCoordinatePC8bVector3P11TerrainTypeP8bVector3Pb, TopologyCoordinate_GetElevation, 14,
            "TopologyCoordinate::GetElevation")
NATIVE_HOOK(HOOK_GuessGroundForce__5WheelP8bVector2i, Wheel_GuessGroundForce, 15, "Wheel::GuessGroundForce")
NATIVE_HOOK(HOOK_IterateForces__10PhysicsCar, PhysicsCar_IterateForces, 16, "PhysicsCar::IterateForces")
NATIVE_HOOK(HOOK_ClipPlanes__13VCVoronoiClipP20VCTransformedFeatureP14VCVoronoiPlanei, VCVoronoiClip_ClipPlanes, 17,
            "VCVoronoiClip::ClipPlanes")
NATIVE_HOOK(HOOK_CheckVertexVertex__9VCWitnessP11VCTransformT1P20VCTransformedFeatureT3, VCWitness_CheckVertexVertex, 18,
            "VCWitness::CheckVertexVertex")
NATIVE_HOOK(HOOK_CheckVertexEdge__9VCWitnessP11VCTransformT1P20VCTransformedFeatureT3, VCWitness_CheckVertexEdge, 19,
            "VCWitness::CheckVertexEdge")
NATIVE_HOOK(HOOK_CheckVertexFace__9VCWitnessP11VCTransformT1P20VCTransformedFeatureT3, VCWitness_CheckVertexFace, 20,
            "VCWitness::CheckVertexFace")

// AcidEffectSystem::DoTimeStep has its hook in phase.cpp (the phase's clock, then the port's particles, native.cpp): the native one runs
// in there in place of the generated one. Not under HP2_HOTCHECK: bGetTicker reads the host's clock (COP0 Count), so two runs never
// agree on UpdateTime, and TriggerEmitter's hook would give the port's particles twice; the stand is its check
void native_hot_DoTimeStep(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    AcidEffectSystem_DoTimeStep(c);
}
// AcidEffectSystem::RenderEffects likewise (phase.cpp: the phase's clock, the port's own sprites when Particles is not Original)
void native_hot_RenderEffects(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    AcidEffectSystem_RenderEffects(c);
}
// AcidEffectSystem::TriggerEmitter likewise (native.cpp: the port's own particles from the same call when Particles is High)
void native_hot_TriggerEmitter(Ctx &c, void (*orig)(Ctx &))
{
    if (!g_native) return orig(c);
    if (g_irq_pending) ps2_take_interrupts(c);
    AcidEffectSystem_TriggerEmitter(c);
}
