// Adapted from codepdbh/nfsmw-android (5f581c6). SPDX-License-Identifier: GPL-3.0-only
package com.awrecomp.android;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * On-screen Xbox 360 pad for Alan Wake: both sticks, D-pad, A/B/X/Y, LB/RB,
 * LT/RT and Back/Start. Positions and sizes are fractions of the view, and the
 * state is only pushed to the SDK when it changes.
 */
public final class TouchControlsView extends View {
    // XInput button bits.
    static final int DPAD_UP = 0x0001, DPAD_DOWN = 0x0002, DPAD_LEFT = 0x0004, DPAD_RIGHT = 0x0008;
    static final int START = 0x0010, BACK = 0x0020, LTHUMB = 0x0040, RTHUMB = 0x0080;
    static final int LB = 0x0100, RB = 0x0200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;

    private static final int BUTTON = 0, STICK = 1, DPAD = 2, PEDAL = 3;
    private static final int TRIGGER_NONE = 0, TRIGGER_LEFT = 1, TRIGGER_RIGHT = 2;

    static native void nativeSetTouchState(int buttons, int leftX, int leftY, int rightX, int rightY,
                                           int leftTrigger, int rightTrigger);

    static final class Control {
        final String id;
        final int type;
        final String label;
        final int mask;
        final int trigger;
        final int color;
        final float x, y, size;
        boolean pressed;
        int dpad;
        int pointer = -1;
        float originX, originY;
        float knobX, knobY;

        Control(String id, int type, String label, int mask, int trigger, int color,
                float x, float y, float size) {
            this.id = id;
            this.type = type;
            this.label = label;
            this.mask = mask;
            this.trigger = trigger;
            this.color = color;
            this.x = x;
            this.y = y;
            this.size = size;
        }
    }

    private final List<Control> controls = new ArrayList<>();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();

    private float opacity = 0.55f;
    private int lastButtons = -1, lastLX, lastLY, lastRX, lastRY, lastLT = -1, lastRT = -1;

    public TouchControlsView(Context context) {
        super(context);
        setClickable(true);
        text.setTypeface(Typeface.DEFAULT_BOLD);
        text.setTextAlign(Paint.Align.CENTER);
        stroke.setStyle(Paint.Style.STROKE);
        createControls();
    }

    private void add(Control c) {
        controls.add(c);
    }

    private void createControls() {
        final int grey = 0xFF2A3440;
        // Left hand: move stick, D-pad, LB/LT.
        add(new Control("ls", STICK, "", 0, TRIGGER_NONE, grey, .14f, .70f, .40f));
        add(new Control("dpad", DPAD, "", 0, TRIGGER_NONE, grey, .09f, .28f, .24f));
        add(new Control("lb", BUTTON, "LB", LB, TRIGGER_NONE, grey, .08f, .09f, .11f));
        add(new Control("lt", PEDAL, "LT", 0, TRIGGER_LEFT, 0xFF6B2323, .24f, .10f, .12f));
        // Right hand: look stick, face buttons, RB/RT.
        add(new Control("rs", STICK, "", 0, TRIGGER_NONE, grey, .84f, .70f, .36f));
        add(new Control("a", BUTTON, "A", A, TRIGGER_NONE, 0xFF2E7D32, .84f, .40f, .115f));
        add(new Control("b", BUTTON, "B", B, TRIGGER_NONE, 0xFFC62828, .93f, .31f, .115f));
        add(new Control("x", BUTTON, "X", X, TRIGGER_NONE, 0xFF1565C0, .75f, .31f, .115f));
        add(new Control("y", BUTTON, "Y", Y, TRIGGER_NONE, 0xFFF9A825, .84f, .22f, .115f));
        add(new Control("rb", BUTTON, "RB", RB, TRIGGER_NONE, grey, .92f, .09f, .11f));
        add(new Control("rt", PEDAL, "RT", 0, TRIGGER_RIGHT, 0xFF1E5E3A, .76f, .10f, .12f));
        // Middle: Back and Start.
        add(new Control("back", BUTTON, "BACK", BACK, TRIGGER_NONE, grey, .44f, .08f, .095f));
        add(new Control("start", BUTTON, "START", START, TRIGGER_NONE, grey, .56f, .08f, .095f));
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        final int action = event.getActionMasked();
        if (action == MotionEvent.ACTION_CANCEL) {
            releaseAll();
            return true;
        }
        final int liftedIndex = (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP)
                ? event.getActionIndex() : -1;
        final int buttonsBefore = buttonState();

        // Sticks hold on to the finger that grabbed them.
        for (Control c : controls) {
            if (c.type != STICK || c.pointer < 0) {
                continue;
            }
            int index = event.findPointerIndex(c.pointer);
            if (index < 0 || index == liftedIndex) {
                c.pointer = -1;
                c.knobX = c.knobY = 0f;
                continue;
            }
            float radius = radius(c);
            c.knobX = clamp((event.getX(index) - c.originX) / radius, -1f, 1f);
            c.knobY = clamp((event.getY(index) - c.originY) / radius, -1f, 1f);
            float length = (float) Math.hypot(c.knobX, c.knobY);
            if (length > 1f) {
                c.knobX /= length;
                c.knobY /= length;
            }
        }
        // A new finger on a stick grabs it; the stick centres itself under it.
        if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) {
            int index = event.getActionIndex();
            float px = event.getX(index), py = event.getY(index);
            Control stick = hitStick(px, py);
            if (stick != null && stick.pointer < 0) {
                stick.pointer = event.getPointerId(index);
                stick.originX = px;
                stick.originY = py;
                stick.knobX = stick.knobY = 0f;
            }
        }
        // Buttons, pedals and the D-pad follow every finger not holding a stick.
        for (Control c : controls) {
            c.pressed = false;
            c.dpad = 0;
        }
        for (int i = 0; i < event.getPointerCount(); i++) {
            if (i == liftedIndex || holdsStick(event.getPointerId(i))) {
                continue;
            }
            float px = event.getX(i), py = event.getY(i);
            Control c = hitAny(px, py);
            if (c == null || c.type == STICK) {
                continue;
            }
            if (c.type == DPAD) {
                c.dpad |= dpadBits(c, px, py);
            } else {
                c.pressed = true;
            }
        }
        final int buttonsAfter = buttonState();
        if ((buttonsAfter & ~buttonsBefore) != 0) {
            performHapticFeedback(android.view.HapticFeedbackConstants.VIRTUAL_KEY);
        }
        send();
        if (!THROTTLE_REDRAW || buttonsAfter != buttonsBefore
                || event.getActionMasked() != MotionEvent.ACTION_MOVE) {
            invalidate();
        } else if (!redrawPending) {
            // A stick drag sends ~120 events/s; each full-screen overlay redraw makes SurfaceFlinger
            // recompose on the GPU the game already saturates, stalling presents 200-500 ms.
            redrawPending = true;
            postDelayed(redraw, 100);
        }
        return true;
    }

    private final boolean THROTTLE_REDRAW = getContext().getPackageName().endsWith(".nr");
    private boolean redrawPending;
    private final Runnable redraw = () -> {
        redrawPending = false;
        invalidate();
    };

    private boolean holdsStick(int pointerId) {
        for (Control c : controls) {
            if (c.type == STICK && c.pointer == pointerId) {
                return true;
            }
        }
        return false;
    }

    private int dpadBits(Control c, float px, float py) {
        float dx = px - c.x * getWidth(), dy = py - c.y * getHeight();
        if (Math.hypot(dx, dy) < radius(c) * .2f) {
            return 0;
        }
        double angle = Math.toDegrees(Math.atan2(-dy, dx));
        if (angle < 0) {
            angle += 360;
        }
        int bits = 0;
        if (angle < 67.5 || angle > 292.5) bits |= DPAD_RIGHT;
        if (angle > 22.5 && angle < 157.5) bits |= DPAD_UP;
        if (angle > 112.5 && angle < 247.5) bits |= DPAD_LEFT;
        if (angle > 202.5 && angle < 337.5) bits |= DPAD_DOWN;
        return bits;
    }

    private Control hitStick(float px, float py) {
        Control best = null;
        double bestDistance = Double.MAX_VALUE;
        for (Control c : controls) {
            if (c.type != STICK) {
                continue;
            }
            double d = Math.hypot(px - c.x * getWidth(), py - c.y * getHeight()) / radius(c);
            if (d <= 1.15 && d < bestDistance) {
                bestDistance = d;
                best = c;
            }
        }
        return best;
    }

    private Control hitAny(float px, float py) {
        Control best = null;
        double bestDistance = Double.MAX_VALUE;
        for (Control c : controls) {
            if (!contains(c, px, py, c.type == STICK ? 1.15f : 1.08f)) {
                continue;
            }
            double d = Math.hypot(px - c.x * getWidth(), py - c.y * getHeight()) / radius(c);
            if (d < bestDistance) {
                bestDistance = d;
                best = c;
            }
        }
        return best;
    }

    private boolean contains(Control c, float px, float py, float slack) {
        float cx = c.x * getWidth(), cy = c.y * getHeight();
        if (c.type == PEDAL) {
            float halfW = pedalWidth(c) * .5f * slack, halfH = c.size * getHeight() * .5f * slack;
            return Math.abs(px - cx) <= halfW && Math.abs(py - cy) <= halfH;
        }
        return Math.hypot(px - cx, py - cy) <= radius(c) * slack;
    }

    private float radius(Control c) {
        return c.size * getHeight() * .5f;
    }

    private float pedalWidth(Control c) {
        return c.size * getHeight() * .55f;
    }

    private void releaseAll() {
        for (Control c : controls) {
            c.pressed = false;
            c.dpad = 0;
            c.pointer = -1;
            c.knobX = c.knobY = 0f;
        }
        send();
        invalidate();
    }

    private int buttonState() {
        int buttons = 0;
        for (Control c : controls) {
            if (c.type == BUTTON && c.pressed) {
                buttons |= c.mask;
            } else if (c.type == DPAD) {
                buttons |= c.dpad;
            }
        }
        return buttons;
    }

    private void send() {
        int buttons = buttonState();
        int lx = 0, ly = 0, rx = 0, ry = 0, lt = 0, rt = 0;
        for (Control c : controls) {
            if (c.type == STICK) {
                boolean left = c.id.equals("ls");
                if (left) {
                    lx = axis(c.knobX);
                    ly = axis(-c.knobY);
                } else {
                    rx = axis(c.knobX);
                    ry = axis(-c.knobY);
                }
            } else if (c.type == PEDAL && c.pressed) {
                if (c.trigger == TRIGGER_LEFT) lt = 255;
                else if (c.trigger == TRIGGER_RIGHT) rt = 255;
            }
        }
        if (buttons == lastButtons && lx == lastLX && ly == lastLY && rx == lastRX && ry == lastRY
                && lt == lastLT && rt == lastRT) {
            return;
        }
        lastButtons = buttons;
        lastLX = lx;
        lastLY = ly;
        lastRX = rx;
        lastRY = ry;
        lastLT = lt;
        lastRT = rt;
        nativeSetTouchState(buttons, lx, ly, rx, ry, lt, rt);
    }

    private static int axis(float v) {
        return Math.round(clamp(v, -1f, 1f) * 32767f);
    }

    private static float clamp(float v, float lo, float hi) {
        return v < lo ? lo : (v > hi ? hi : v);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        for (Control c : controls) {
            drawControl(canvas, c);
        }
    }

    private void drawControl(Canvas canvas, Control c) {
        final float cx = c.x * getWidth(), cy = c.y * getHeight(), r = radius(c);
        final int a = Math.round(opacity * 255f);
        switch (c.type) {
            case STICK: {
                boolean held = c.pointer >= 0;
                float bx = held ? c.originX : cx, by = held ? c.originY : cy;
                fill.setColor(withAlpha(0xFF101820, a * 110 / 255));
                canvas.drawCircle(bx, by, r, fill);
                stroke.setStrokeWidth(Math.max(2f, r * .03f));
                stroke.setColor(withAlpha(0xFFEAF2FA, a * 160 / 255));
                canvas.drawCircle(bx, by, r, stroke);
                float knobR = r * .42f;
                float kx = bx + c.knobX * (r - knobR);
                float ky = by + c.knobY * (r - knobR);
                fill.setColor(withAlpha(held ? 0xFFFF9A32 : 0xFF3A4654, a * 220 / 255));
                canvas.drawCircle(kx, ky, knobR, fill);
                canvas.drawCircle(kx, ky, knobR, stroke);
                break;
            }
            case DPAD: {
                float arm = r * .36f;
                fill.setColor(withAlpha(0xFF101820, a * 110 / 255));
                canvas.drawCircle(cx, cy, r, fill);
                stroke.setStrokeWidth(Math.max(2f, r * .03f));
                stroke.setColor(withAlpha(0xFFEAF2FA, a * 160 / 255));
                canvas.drawCircle(cx, cy, r, stroke);
                drawArrow(canvas, cx, cy - r * .6f, arm, 0, (c.dpad & DPAD_UP) != 0, a);
                drawArrow(canvas, cx, cy + r * .6f, arm, 180, (c.dpad & DPAD_DOWN) != 0, a);
                drawArrow(canvas, cx - r * .6f, cy, arm, 270, (c.dpad & DPAD_LEFT) != 0, a);
                drawArrow(canvas, cx + r * .6f, cy, arm, 90, (c.dpad & DPAD_RIGHT) != 0, a);
                break;
            }
            case PEDAL: {
                float hw = pedalWidth(c) * .5f, hh = c.size * getHeight() * .5f;
                rect.set(cx - hw, cy - hh, cx + hw, cy + hh);
                float corner = hw * .35f;
                fill.setColor(withAlpha(c.pressed ? 0xFFFF9A32 : c.color, a * 200 / 255));
                canvas.drawRoundRect(rect, corner, corner, fill);
                stroke.setStrokeWidth(Math.max(2f, hw * .05f));
                stroke.setColor(withAlpha(c.pressed ? 0xFFFFD18A : 0xFFEAF2FA, a * 190 / 255));
                canvas.drawRoundRect(rect, corner, corner, stroke);
                label(canvas, c.label, cx, cy + hw * .18f, hw * .42f, a);
                break;
            }
            default: {
                fill.setColor(withAlpha(0xFF000000, a * 80 / 255));
                canvas.drawCircle(cx, cy + r * .06f, r * 1.02f, fill);
                fill.setColor(withAlpha(c.pressed ? 0xFFFF9A32 : 0xFF18232E, a * 190 / 255));
                canvas.drawCircle(cx, cy, r, fill);
                stroke.setStrokeWidth(Math.max(2.5f, r * .08f));
                stroke.setColor(withAlpha(c.pressed ? 0xFFFFD18A : c.color == 0xFF2A3440 ? 0xFFEAF2FA : c.color,
                        a * 230 / 255));
                canvas.drawCircle(cx, cy, r - stroke.getStrokeWidth() * .5f, stroke);
                boolean shortLabel = c.label.length() <= 2;
                float main = shortLabel ? r * (c.label.length() == 1 ? .85f : .6f) : r * .40f;
                label(canvas, c.label, cx, cy + main * .36f, main, a);
                break;
            }
        }
    }

    private void drawArrow(Canvas canvas, float x, float y, float size, float rotation, boolean on, int a) {
        canvas.save();
        canvas.rotate(rotation, x, y);
        fill.setColor(withAlpha(on ? 0xFFFF9A32 : 0xFFEAF2FA, a * (on ? 240 : 170) / 255));
        android.graphics.Path p = new android.graphics.Path();
        p.moveTo(x, y - size * .5f);
        p.lineTo(x + size * .5f, y + size * .35f);
        p.lineTo(x - size * .5f, y + size * .35f);
        p.close();
        canvas.drawPath(p, fill);
        canvas.restore();
    }

    private void label(Canvas canvas, String s, float x, float baseline, float size, int a) {
        if (s == null || s.isEmpty()) {
            return;
        }
        text.setTextSize(size);
        text.setColor(withAlpha(0xFFFFFFFF, a));
        text.setShadowLayer(size * .15f, 0f, size * .05f, withAlpha(0xFF000000, a));
        canvas.drawText(s, x, baseline, text);
        text.clearShadowLayer();
    }

    private static int withAlpha(int color, int alpha) {
        return (color & 0x00FFFFFF) | (Math.max(0, Math.min(255, alpha)) << 24);
    }
}
