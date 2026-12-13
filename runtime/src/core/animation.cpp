#include "core_internal.h"
#include <algorithm>
#include <cmath>

namespace pet {
namespace {

Vec4 sample(const Channel& ch, float time) {
    const auto& t = ch.times;
    const auto& v = ch.values;
    const bool cubic = ch.interp == Interp::cubic;
    const bool rotation = ch.path == Path::rotation;
    if (time <= t.front()) return v[cubic ? 1 : 0];
    if (time >= t.back()) return v[v.size() - (cubic ? 2 : 1)];
    const size_t right = std::upper_bound(t.begin(), t.end(), time) - t.begin();
    const size_t left = right - 1;
    if (ch.interp == Interp::step) return v[left];
    const float span = t[right] - t[left];
    const float u = (time - t[left]) / span;
    if (!cubic) {
        if (rotation) return slerp(v[left], v[right], u);
        return v[left] * (1-u) + v[right] * u;
    }
    const float u2 = u*u, u3 = u2*u;
    const Vec4 p = v[3*left+1] * (2*u3 - 3*u2 + 1)
                 + v[3*left+2] * ((u3 - 2*u2 + u) * span)
                 + v[3*right+1] * (3*u2 - 2*u3)
                 + v[3*right] * ((u3 - u2) * span);
    return rotation ? unit_quat(p) : p;
}

void evaluate(const pet_ctx& ctx, Track& track, double delta, std::vector<Pose>& pose) {
    for (size_t i = 0; i < pose.size(); ++i) pose[i] = ctx.bones[i].rest;
    if (track.clip < 0) return;
    const Clip& clip = ctx.clips[track.clip];
    const double duration = clip.duration;
    track.time += delta;
    if (track.loop && duration > 0 && (track.time >= duration || track.time < 0)) {
        track.time = std::fmod(track.time, duration);
        if (track.time < 0) track.time += duration;
    } else {
        track.time = std::clamp(track.time, 0.0, duration);
    }
    for (const auto& ch : clip.channels) {
        const Vec4 v = sample(ch, static_cast<float>(track.time));
        Pose& p = pose[ch.bone];
        switch (ch.path) {
        case Path::translation: p.t = v; break;
        case Path::rotation: p.r = v; break;
        case Path::scale: p.s = v; break;
        }
    }
}

float smoothstep(float u) {
    return u*u*(3 - 2*u);
}

void follow(GazeAngles& current, GazeAngles target, double rate, double dt) {
    const float alpha = static_cast<float>(-std::expm1(-rate * dt));
    current.yaw += (target.yaw - current.yaw) * alpha;
    current.pitch += (target.pitch - current.pitch) * alpha;
}

constexpr double blink_duration = 0.16, blink_close_time = 0.065;
constexpr double blink_min_interval = 2.8, blink_max_interval = 5.5;

double next_blink_interval(pet_ctx& ctx) {
    ctx.blink_rng = ctx.blink_rng * 1664525u + 1013904223u;
    return blink_min_interval + (blink_max_interval - blink_min_interval) *
           (ctx.blink_rng / 4294967295.0);
}

void update_gaze(pet_ctx& ctx, double dt) {
    if (!ctx.gaze_enabled || dt == 0) return;
    if (!ctx.immediate_gaze()) {
        follow(ctx.gaze_body, ctx.gaze_target, 5.5, dt);
        follow(ctx.gaze_eyes, ctx.gaze_target, 12, dt);
    }
    if (!ctx.auto_blink || ctx.upper_eyelid_bones.empty()) return;
    // A long pause discards missed blinks rather than walking an unbounded timeline.
    if (dt > blink_max_interval) {
        ctx.blink_interval = 0;
        ctx.blink_weight = 0;
        return;
    }
    if (ctx.blink_interval == 0) {
        ctx.blink_time = blink_duration; // start open, and wait a full interval
        ctx.blink_interval = blink_duration + next_blink_interval(ctx);
    }
    ctx.blink_time += dt;
    while (ctx.blink_time >= ctx.blink_interval) {
        ctx.blink_time -= ctx.blink_interval;
        ctx.blink_interval = next_blink_interval(ctx);
    }
    const double t = ctx.blink_time;
    if (t >= blink_duration) ctx.blink_weight = 0;
    else {
        const double u = t < blink_close_time ? t / blink_close_time :
                         (blink_duration - t) / (blink_duration - blink_close_time);
        ctx.blink_weight = smoothstep(static_cast<float>(u));
    }
}

} // namespace

void animate(pet_ctx& ctx, double dt) {
    const double delta = dt * ctx.speed;
    evaluate(ctx, ctx.current, delta, ctx.pose);
    if (ctx.fade_duration > 0) {
        ctx.fade_time += dt;
        if (ctx.fade_time >= ctx.fade_duration) {
            ctx.outgoing = {};
            ctx.fade_duration = 0;
        } else {
            evaluate(ctx, ctx.outgoing, delta, ctx.outgoing_pose);
            const float u = static_cast<float>(ctx.fade_time / ctx.fade_duration);
            const float alpha = smoothstep(u);
            for (size_t i = 0; i < ctx.pose.size(); ++i) {
                const Pose& a = ctx.outgoing_pose[i];
                Pose& b = ctx.pose[i];
                b.t = a.t * (1-alpha) + b.t * alpha;
                b.s = a.s * (1-alpha) + b.s * alpha;
                b.r = slerp(a.r, b.r, alpha);
            }
        }
    }
    update_gaze(ctx, dt);
    update_world(ctx);
    update_skin(ctx);
}

} // namespace pet
