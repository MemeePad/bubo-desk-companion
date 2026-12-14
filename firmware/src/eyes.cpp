#include "eyes.h"

namespace eyes {
namespace {

using style::Pose;
using style::Shape;

constexpr uint32_t BLINK_MS = 150;

Shape shapeOf(Face f) {
  switch (f) {
    case Face::Happy: return Shape::Happy;
    case Face::Sleep: return Shape::Sleep;
    case Face::Love: return Shape::Heart;
    default: return Shape::Round;
  }
}
bool isReaction(Face f) { return f == Face::Happy || f == Face::Love; }
bool canBlink(Face f) { return shapeOf(f) == Shape::Round; }

}

const char *name(Face f) {
  switch (f) {
    case Face::Neutral: return "neutral";
    case Face::Happy: return "happy";
    case Face::Sleep: return "sleep";
    case Face::Listen: return "listen";
    case Face::Love: return "love";
    case Face::Curious: return "curious";
    case Face::Focus: return "focus";
  }
  return "?";
}

void Animator::set(Face f, uint32_t holdMs) {
  if (holdMs) {
    temp_ = f;
    tempUntil_ = millis() + holdMs;
  } else {
    base_ = f;
    tempUntil_ = 0;
  }
}

Face Animator::wanted(uint32_t now) const {
  if (tempUntil_ && (int32_t)(now - tempUntil_) < 0) return temp_;
  if (hover_ && (base_ == Face::Neutral || base_ == Face::Listen)) return Face::Curious;
  return base_;
}

Pose Animator::pose(Face f, int side) const {
  Pose p;
  switch (f) {
    case Face::Listen: p.scale = 1.13f; p.pupil = 0.58f; break;
    case Face::Curious:
      p.scale = side < 0 ? 0.87f : 1.16f;
      p.pupil = side < 0 ? 0.56f : 0.60f;
      p.dy = side < 0 ? -0.32f : -0.39f;
      p.lookY = -0.19f;
      break;
    case Face::Focus: p.pupil = 0.46f; p.lookY = 0.16f; p.lid = 1; break;
    default: break;
  }
  return p;
}

bool Animator::tick(uint32_t now) {
  bool changed = dirty_;
  dirty_ = false;
  if (tempUntil_ && (int32_t)(now - tempUntil_) >= 0) tempUntil_ = 0;

  const Face w = wanted(now);
  const bool stale = now - lastTick_ > 500;
  lastTick_ = now;
  if (stale && w != to_) {
    from_ = to_ = w;
    animating_ = false;
    changed = true;
  }
  if (w != to_) {
    const float t = animating_ ? (float)(now - animStart_) / style::NORMAL : 1;
    for (int k = 0; k < 2; k++) {
      const int side = k ? 1 : -1;
      Pose cur = pose(to_, side);
      if (animating_ && shapeOf(from_) == Shape::Round && shapeOf(to_) == Shape::Round)
        cur = style::lerp(fromPose_[k], pose(to_, side), style::ease(t));
      fromPose_[k] = cur;
    }
    from_ = animating_ && t < 0.5f && shapeOf(from_) != shapeOf(to_) ? from_ : to_;
    to_ = w;
    animating_ = true;
    animStart_ = now;
    blinking_ = false;
    changed = true;
  }
  if (animating_) {
    if (now - animStart_ >= style::NORMAL) animating_ = false;
    changed = true;
  }

  if (!animating_ && canBlink(to_)) {
    if (!blinking_ && now >= nextBlink_) { blinking_ = true; blinkStart_ = now; }
    if (now >= nextGlance_) {
      nextGlance_ = now + random(2500, 7000);
      gx0_ = gx1_; gy0_ = gy1_;
      gx1_ = random(-1, 2) * random(4, 10) / 31.0f;
      gy1_ = random(-1, 2) * random(2, 6) / 31.0f;
      glancing_ = true;
      glanceStart_ = now;
    }
  }
  if (blinking_) {
    if (now - blinkStart_ >= BLINK_MS) {
      blinking_ = false;
      nextBlink_ = now + random(2200, 6000);
    }
    changed = true;
  }
  if (glancing_) {
    if (now - glanceStart_ >= style::QUICK) glancing_ = false;
    changed = true;
  }
  return changed;
}

void Animator::draw(LGFX_Sprite &s, float cx, float cy, float R, float dx, uint32_t now) {
  const float tAnim = animating_ ? (float)(now - animStart_) / style::NORMAL : 1;
  float open = 1;
  if (blinking_) {
    const float t = (float)(now - blinkStart_) / BLINK_MS;
    open = 1 - (t < 0.5f ? style::ease(t * 2) : 1 - style::ease((t - 0.5f) * 2));
  }
  const float g = glancing_ ? style::ease((float)(now - glanceStart_) / style::QUICK) : 1;
  const float gx = style::lerp(gx0_, gx1_, g), gy = style::lerp(gy0_, gy1_, g);

  Shape drawn = shapeOf(to_);
  float drawnOpen = open;
  for (int k = 0; k < 2; k++) {
    const int side = k ? 1 : -1;
    const float ex = cx + side * dx;
    Pose p = pose(to_, side);
    const float gk = to_ == Face::Focus ? 0.5f : to_ == Face::Curious ? 0 : 1;
    p.lookX += gx * gk;
    p.lookY += to_ == Face::Curious || to_ == Face::Focus ? 0 : gy;

    if (!animating_) {
      style::eye(s, ex, cy, R, drawn, p, open);
    } else if (shapeOf(from_) == Shape::Round && shapeOf(to_) == Shape::Round) {
      style::eye(s, ex, cy, R, Shape::Round, style::lerp(fromPose_[k], p, style::ease(tAnim)), open);
    } else if (tAnim < 0.5f) {
      drawn = shapeOf(from_);
      drawnOpen = 1 - style::ease(tAnim * 2);
      style::eye(s, ex, cy, R, drawn, fromPose_[k], drawnOpen);
    } else {
      const float u = (tAnim - 0.5f) * 2;
      if (isReaction(to_)) p.scale *= style::lerp(0.75f, 1.0f, style::pop(u));
      drawnOpen = style::ease(u);
      style::eye(s, ex, cy, R, drawn, p, drawnOpen);
    }
  }
  if ((drawn == Shape::Happy || drawn == Shape::Heart) && drawnOpen > 0.5f && R >= 20) {
    const float y = cy + (drawn == Shape::Happy ? 0.97f : 1.23f) * R;
    style::cheeks(s, cx - dx, cx + dx, y, R);
  }
}

}
