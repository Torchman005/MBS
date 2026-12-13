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
            for (size_t i = 0; i < ctx.pose.size(); ++i) {
                const Pose& a = ctx.outgoing_pose[i];
                Pose& b = ctx.pose[i];
                b.t = a.t * (1-u) + b.t * u;
                b.s = a.s * (1-u) + b.s * u;
                b.r = slerp(a.r, b.r, u);
            }
        }
    }
    update_world(ctx);
    update_skin(ctx);
}

} // namespace pet
