// Ported from XDroid360 (github.com/udarmolota/XDroid360 @68fb1c7), MIT License,
// Copyright (c) 2026 udarmolota. See licenses/XDroid360-LICENSE.
package com.awrecomp.android;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

import java.util.HashMap;
import java.util.Map;

/**
 * An on-screen Xbox gamepad drawn over the game, laid out as Zomdroid's default gamepad
 * controls (its default_controls.json: positions in fractions of the screen, sizes in its
 * units where the unit is the width / 2560): sticks at fixed places low on both sides, the
 * D-pad above the left one, A/B/X/Y above the right one, bumpers and triggers in the upper
 * corners, Back and Start along the top, L3 and R3 in the bottom corners. Every pointer
 * drives one element; the state goes to the game on each change
 * ({@link VirtualPad#nativeSetState}). A small switch (V, top centre by default) hides the pad
 * (touches then pass through to the game's surface); held for a moment, it turns the edit
 * mode on and off, in which the elements are dragged into place.
 *
 * <p>Each element (a button, the D-pad, a stick, the V switch) has a key ("b" + its bit,
 * "dpad", "left", "right", "toggle"); its position (key + "x"/"y", fractions of the screen),
 * size (key + "s", 0.5-2 of the default) and transparency (key + "t", 0-1) are kept in the
 * instance's preferences. The launcher's editor (PadEditorActivity) sets all three and moves
 * the V switch too; the in-game edit mode only moves the other elements.
 */
public class VirtualPadView extends View {
    private static final int MAX_POINTERS = 32; // Android MotionEvent pointer IDs are 0..31.

    // Elements a pointer can hold.
    private static final int NONE = 0, LEFT_STICK = 1, RIGHT_STICK = 2, DPAD = 3, BUTTON = 4, TOGGLE = 5, DRAG = 6, LOOK_SWIPE = 7;
    private static final long EDIT_HOLD_MS = 600;
    private static final String PREFS = "virtual_pad";
    /** The layout file's format: 2 adds sizes and opacities (format 1, positions only, still imports). */
    private static final int LAYOUT_FORMAT = 2;
    static final float MIN_SCALE = 0.5f, MAX_SCALE = 2f;
    /**
     * The default look (half-see-through buttons) counts as 20% transparency: less makes an
     * element more solid, up to fully opaque at 0%; more fades it, to invisible at 100%.
     */
    static final float DEFAULT_TRANSPARENCY = 0.2f;

    static final String DPAD_KEY = "dpad", LEFT_KEY = "left", RIGHT_KEY = "right", TOGGLE_KEY = "toggle";

    private final Paint stroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint colorStroke = new Paint(Paint.ANTI_ALIAS_FLAG); // a face button's outline
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pressedFill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint arrowFill = new Paint(Paint.ANTI_ALIAS_FLAG); // the D-pad's arrows
    private final Paint iconStroke = new Paint(Paint.ANTI_ALIAS_FLAG); // Back's and Start's icons
    // The paints an element's transparency changes, and their own alpha in the default look.
    private final Paint[] alphaPaints = { stroke, fill, pressedFill, text, arrowFill, iconStroke };
    private final int[] baseAlpha = new int[alphaPaints.length];
    private float currentTransparency = DEFAULT_TRANSPARENCY;
    private final RectF iconOval = new RectF();
    private final android.graphics.Path arrow = new android.graphics.Path();

    private boolean shown = true;
    private boolean editing = false;
    // A physical gamepad is in use (GameActivity): nothing is drawn, not even the V switch, until
    // the screen is touched again.
    private boolean gamepadInUse;
    private long toggleDownTime;
    private final Paint editStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint selectedStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint gridPaint = new Paint();
    // Drag: which element (its key) and the grab offset; where the finger went down, and whether
    // it has moved since (a touch that didn't move selects the element in the launcher's editor).
    private final String[] dragTarget = new String[MAX_POINTERS];
    private final float[] dragDx = new float[MAX_POINTERS], dragDy = new float[MAX_POINTERS];
    private final float[] downX = new float[MAX_POINTERS], downY = new float[MAX_POINTERS];
    private final boolean[] moved = new boolean[MAX_POINTERS];
    private final SharedPreferences prefs;
    private boolean vibrateOnTouch;
    private boolean touchMode;
    private float savedLeftBaseX, savedLeftBaseY;
    private float lastLookX, lastLookY;
    private long lastLookTime;
    private static final long LOOK_IDLE_MS = 42;
    // Restore Fix 4 swipe response. Launcher sensitivity is intentionally not exposed.
    private static final float TOUCH_LOOK_BOOST = 9.0f;
    // Per pointer: the element and, for a button or the D-pad, its bits.
    private final int[] element = new int[MAX_POINTERS];
    private final int[] bit = new int[MAX_POINTERS];

    // The state sent to the game.
    private int buttons;
    private float leftX, leftY, rightX, rightY, leftTrigger, rightTrigger;

    // Sticks: fixed bases, knobs follow the finger. Each has its own size.
    private float leftBaseX, leftBaseY, rightBaseX, rightBaseY;
    private float leftRadius, rightRadius, baseStickRadius;
    private int leftStickPointer = -1, rightStickPointer = -1;
    private float leftKnobX, leftKnobY, rightKnobX, rightKnobY;

    // Reset swipe-look only after all of its dependent instance fields are declared.
    private final Runnable stopLook = () -> {
        if (touchMode && rightStickPointer >= 0 && element[rightStickPointer] == LOOK_SWIPE) {
            rightX = rightY = 0f;
            send();
        }
    };

    // Buttons: circles and rounded rectangles, laid out in onSizeChanged.
    private static final class Button {
        final int bit; final String label; final boolean trigger; final String key;
        int outline; // 0: the common grey; the face buttons have the Xbox colours
        float cx, cy, r, w, h; RectF rect;
        float baseR, baseW, baseH; // the default size, before the element's scale
        Button(int bit, String label, boolean trigger) { this.bit = bit; this.label = label; this.trigger = trigger; key = "b" + bit; }
        Button(int bit, String label, int outline) { this(bit, label, false); this.outline = outline; }
        boolean hit(float x, float y) {
            if (rect != null) return rect.contains(x, y);
            float dx = x - cx, dy = y - cy;
            return dx * dx + dy * dy <= r * r * 1.3f;
        }
    }
    // Trigger "bits" outside the game's button bits.
    private static final int LT = 0x10000, RT = 0x20000;
    private final Button[] buttonList = {
        new Button(VirtualPad.A, "A", 0xD060C040), new Button(VirtualPad.B, "B", 0xD0E04040),
        new Button(VirtualPad.X, "X", 0xD04090F0), new Button(VirtualPad.Y, "Y", 0xD0F0C830),
        new Button(VirtualPad.LB, "LB", false), new Button(VirtualPad.RB, "RB", false),
        new Button(LT, "LT", true), new Button(RT, "RT", true),
        new Button(VirtualPad.START, "START", false), new Button(VirtualPad.BACK, "BACK", false),
        new Button(VirtualPad.LEFT_THUMB, "L", false), new Button(VirtualPad.RIGHT_THUMB, "R", false),
    };
    private final RectF dpadRect = new RectF();
    private float dpadCx, dpadCy, dpadSize, baseDpadSize;
    private float toggleCx, toggleCy, toggleR, baseToggleR;
    private float unit;

    // Per element key: size (1 = the default) and transparency (DEFAULT_TRANSPARENCY = as drawn by default).
    private final Map<String, Float> scales = new HashMap<>();
    private final Map<String, Float> transparencies = new HashMap<>();

    public VirtualPadView(Context context) {
        this(context, null);
    }

    /**
     * The layout of one instance (two instances of the same game can differ). Until it is edited
     * it starts from the layout all instances shared before.
     */
    public VirtualPadView(Context context, String instanceId) {
        super(context);
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setColor(0x80CCCCCC);
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(0x28CCCCCC);
        pressedFill.setStyle(Paint.Style.FILL);
        pressedFill.setColor(0x90C9B38C);
        text.setColor(0xA8FFFFFF);
        arrowFill.setStyle(Paint.Style.FILL);
        arrowFill.setColor(0xA8FFFFFF);
        iconStroke.setStyle(Paint.Style.STROKE);
        iconStroke.setStrokeCap(Paint.Cap.ROUND);
        iconStroke.setColor(0xA8FFFFFF);
        text.setTextAlign(Paint.Align.CENTER);
        colorStroke.setStyle(Paint.Style.STROKE);
        editStroke.setStyle(Paint.Style.STROKE);
        editStroke.setColor(0xC0FFD040);
        selectedStroke.setStyle(Paint.Style.STROKE);
        selectedStroke.setColor(0xF040D0FF);
        gridPaint.setColor(0x38FFFFFF);
        gridPaint.setStrokeWidth(Math.max(1f, context.getResources().getDisplayMetrics().density));
        for (int i = 0; i < alphaPaints.length; i++) baseAlpha[i] = alphaPaints[i].getAlpha();
        for (int i = 0; i < MAX_POINTERS; i++) element[i] = NONE;
        prefs = layoutPrefs(context, instanceId);
    }

    /**
     * The instance's pad layout as JSON ({"xdroid360_pad": 2, "positions": {key: value}}), for
     * Export: positions, sizes and opacities; {} when the pad was never edited (the default).
     */
    static String exportLayout(Context context, String instanceId) throws org.json.JSONException {
        org.json.JSONObject positions = new org.json.JSONObject();
        for (Map.Entry<String, ?> kv : layoutPrefs(context, instanceId).getAll().entrySet()) {
            if (kv.getValue() instanceof Float) positions.put(kv.getKey(), ((Float) kv.getValue()).doubleValue());
        }
        return new org.json.JSONObject().put("xdroid360_pad", LAYOUT_FORMAT).put("positions", positions).toString(2);
    }

    /** Replaces the instance's pad layout with one from exportLayout (format 1 or 2); false if it isn't one. */
    static boolean importLayout(Context context, String instanceId, String json) {
        try {
            org.json.JSONObject root = new org.json.JSONObject(json);
            org.json.JSONObject positions = root.optJSONObject("positions");
            int format = root.optInt("xdroid360_pad");
            if (format < 1 || format > LAYOUT_FORMAT || positions == null) return false;
            SharedPreferences.Editor e = layoutPrefs(context, instanceId).edit().clear();
            for (java.util.Iterator<String> it = positions.keys(); it.hasNext(); ) {
                String key = it.next();
                double v = positions.optDouble(key, -1);
                // A size is 0.5-2 of the default; a position or an opacity a fraction.
                boolean ok = key.endsWith("s") ? v >= MIN_SCALE && v <= MAX_SCALE : v >= 0 && v <= 1;
                if (ok) e.putFloat(key, (float) v);
            }
            e.apply();
            return true;
        } catch (org.json.JSONException e) {
            return false;
        }
    }

    private static SharedPreferences layoutPrefs(Context context, String instanceId) {
        SharedPreferences shared = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        if (instanceId == null) return shared;
        SharedPreferences own = context.getSharedPreferences(PREFS + "_" + instanceId, Context.MODE_PRIVATE);
        if (own.getAll().isEmpty() && !shared.getAll().isEmpty()) {
            SharedPreferences.Editor e = own.edit();
            for (Map.Entry<String, ?> kv : shared.getAll().entrySet()) {
                if (kv.getValue() instanceof Float) e.putFloat(kv.getKey(), (Float) kv.getValue());
            }
            e.apply();
        }
        return own;
    }

    /** A light tick when a button or the d-pad is pressed (a per-instance setting); off by default. */
    public void setVibrateOnTouch(boolean on) {
        vibrateOnTouch = on;
    }

    /**
     * A physical gamepad was connected or used (true), or the last one left (false). While one is
     * in use the pad and its V switch step aside, so nothing covers the subtitles; a touch on the
     * screen brings them back. Not while the layout is being edited.
     */
    public void setGamepadInUse(boolean on) {
        if (gamepadInUse == on || (on && editing)) return;
        gamepadInUse = on;
        if (on) { // drop everything held
            for (int i = 0; i < MAX_POINTERS; i++) if (element[i] != NONE) release(i);
        }
        invalidate();
    }

    /** Select input mapping before the view joins the game: fixed pads or touch zones. */
    public void setControlMode(boolean touch) {
        touchMode = touch;
        invalidate();
    }

    private void tick() {
        if (vibrateOnTouch) {
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY, HapticFeedbackConstants.FLAG_IGNORE_VIEW_SETTING);
        }
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        unit = w / 2560f;                 // Zomdroid's pixel scale
        stroke.setStrokeWidth(4 * unit);
        colorStroke.setStrokeWidth(5 * unit);
        baseStickRadius = 160 * unit;
        // The default layout: the author's own arrangement (started from Zomdroid's default
        // gamepad layout); a player's dragged positions override it.
        leftBaseX = 0.168f * w; leftBaseY = 0.8135f * h;
        rightBaseX = 0.801f * w; rightBaseY = 0.7847f * h;
        baseDpadSize = 340 * unit; dpadCx = 0.12f * w; dpadCy = 0.45f * h;
        float d = 160 * unit, ds = 120 * unit;
        circle(VirtualPad.A, 0.8665f * w, 0.5729f * h, d / 2); circle(VirtualPad.B, 0.9158f * w, 0.4668f * h, d / 2);
        circle(VirtualPad.X, 0.8168f * w, 0.4668f * h, d / 2); circle(VirtualPad.Y, 0.8653f * w, 0.3575f * h, d / 2);
        circle(VirtualPad.BACK, 0.16f * w, 0.0741f * h, ds / 2); circle(VirtualPad.START, 0.8288f * w, 0.0612f * h, ds / 2);
        circle(VirtualPad.LEFT_THUMB, 0.05f * w, 0.9f * h, ds / 2); circle(VirtualPad.RIGHT_THUMB, 0.95f * w, 0.9f * h, ds / 2);
        float rw = 240 * unit, rh = 120 * unit;
        rect(VirtualPad.LB, 0.0695f * w, 0.1888f * h, rw, rh); rect(VirtualPad.RB, 0.9332f * w, 0.2046f * h, rw, rh);
        rect(LT, 0.0692f * w, 0.074f * h, rw, rh); rect(RT, 0.933f * w, 0.076f * h, rw, rh);
        toggleCx = 0.5f * w; toggleCy = 0.08f * h; baseToggleR = 48 * unit;
        editStroke.setStrokeWidth(6 * unit);
        selectedStroke.setStrokeWidth(8 * unit);
        // Saved positions, if the pad was edited.
        for (Button b : buttonList) {
            float x = prefs.getFloat(b.key + "x", -1), y = prefs.getFloat(b.key + "y", -1);
            if (x >= 0 && y >= 0) { b.cx = x * w; b.cy = y * h; }
        }
        float x = prefs.getFloat(DPAD_KEY + "x", -1), y = prefs.getFloat(DPAD_KEY + "y", -1);
        if (x >= 0 && y >= 0) { dpadCx = x * w; dpadCy = y * h; }
        x = prefs.getFloat(LEFT_KEY + "x", -1); y = prefs.getFloat(LEFT_KEY + "y", -1);
        if (x >= 0 && y >= 0) { leftBaseX = x * w; leftBaseY = y * h; }
        x = prefs.getFloat(RIGHT_KEY + "x", -1); y = prefs.getFloat(RIGHT_KEY + "y", -1);
        if (x >= 0 && y >= 0) { rightBaseX = x * w; rightBaseY = y * h; }
        x = prefs.getFloat(TOGGLE_KEY + "x", -1); y = prefs.getFloat(TOGGLE_KEY + "y", -1);
        if (x >= 0 && y >= 0) { toggleCx = x * w; toggleCy = y * h; }
        leftKnobX = leftBaseX; leftKnobY = leftBaseY; rightKnobX = rightBaseX; rightKnobY = rightBaseY;
        // Saved sizes and transparencies. (An opacity, key + "a", is the first editor's: a
        // fraction of the default look's.)
        scales.clear();
        transparencies.clear();
        for (String key : keys()) {
            float s = prefs.getFloat(key + "s", 1f);
            float t = prefs.getFloat(key + "t", -1f);
            if (t < 0) {
                float a = prefs.getFloat(key + "a", -1f);
                t = a >= 0 ? DEFAULT_TRANSPARENCY + (1f - a) * (1f - DEFAULT_TRANSPARENCY) : DEFAULT_TRANSPARENCY;
            }
            scales.put(key, Math.max(MIN_SCALE, Math.min(MAX_SCALE, s)));
            transparencies.put(key, Math.max(0f, Math.min(1f, t)));
        }
        applySizes();
        savedLeftBaseX = leftBaseX;
        savedLeftBaseY = leftBaseY;
    }

    /** Every element's key, in drawing order. */
    String[] keys() {
        String[] out = new String[buttonList.length + 4];
        for (int i = 0; i < buttonList.length; i++) out[i] = buttonList[i].key;
        out[buttonList.length] = DPAD_KEY;
        out[buttonList.length + 1] = LEFT_KEY;
        out[buttonList.length + 2] = RIGHT_KEY;
        out[buttonList.length + 3] = TOGGLE_KEY;
        return out;
    }

    /** The elements' sizes from their default sizes and scales, around their current centres. */
    private void applySizes() {
        for (Button b : buttonList) {
            float s = scaleOf(b.key);
            if (b.rect != null) {
                b.w = b.baseW * s; b.h = b.baseH * s;
                b.rect.set(b.cx - b.w / 2, b.cy - b.h / 2, b.cx + b.w / 2, b.cy + b.h / 2);
            } else {
                b.r = b.baseR * s;
            }
        }
        dpadSize = baseDpadSize * scaleOf(DPAD_KEY);
        dpadRect.set(dpadCx - dpadSize / 2, dpadCy - dpadSize / 2, dpadCx + dpadSize / 2, dpadCy + dpadSize / 2);
        leftRadius = baseStickRadius * scaleOf(LEFT_KEY);
        rightRadius = baseStickRadius * scaleOf(RIGHT_KEY);
        toggleR = baseToggleR * scaleOf(TOGGLE_KEY);
    }

    private void moveButton(Button b, float cx, float cy) {
        b.cx = cx; b.cy = cy;
        if (b.rect != null) b.rect.set(cx - b.w / 2, cy - b.h / 2, cx + b.w / 2, cy + b.h / 2);
    }

    private void savePositions() {
        SharedPreferences.Editor e = prefs.edit();
        float w = getWidth(), h = getHeight();
        if (w <= 0 || h <= 0) return;
        for (Button b : buttonList) e.putFloat(b.key + "x", b.cx / w).putFloat(b.key + "y", b.cy / h);
        e.putFloat(DPAD_KEY + "x", dpadCx / w).putFloat(DPAD_KEY + "y", dpadCy / h);
        e.putFloat(LEFT_KEY + "x", leftBaseX / w).putFloat(LEFT_KEY + "y", leftBaseY / h);
        e.putFloat(RIGHT_KEY + "x", rightBaseX / w).putFloat(RIGHT_KEY + "y", rightBaseY / h);
        e.putFloat(TOGGLE_KEY + "x", toggleCx / w).putFloat(TOGGLE_KEY + "y", toggleCy / h);
        for (String key : keys()) e.putFloat(key + "s", scaleOf(key)).putFloat(key + "t", transparencyOf(key)).remove(key + "a");
        e.apply();
    }

    private void circle(int bit, float cx, float cy, float r) {
        Button b = find(bit); b.cx = cx; b.cy = cy; b.r = b.baseR = r; b.rect = null;
    }

    private void rect(int bit, float cx, float cy, float w, float h) {
        Button b = find(bit); b.w = b.baseW = w; b.h = b.baseH = h;
        b.rect = new RectF(cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2); b.cx = cx; b.cy = cy;
    }

    private Button find(int bit) {
        for (Button b : buttonList) if (b.bit == bit) return b;
        throw new IllegalArgumentException();
    }

    private Button findKey(String key) {
        for (Button b : buttonList) if (b.key.equals(key)) return b;
        return null;
    }

    /** Draws what follows at the element's transparency (from the paints' own alpha). */
    private void useTransparency(float t) {
        currentTransparency = t;
        for (int i = 0; i < alphaPaints.length; i++) alphaPaints[i].setAlpha(alphaAt(baseAlpha[i], t));
    }

    /** A paint's alpha at a transparency: its own at the default, 255 at 0, 0 at 1. */
    private static int alphaAt(int base, float t) {
        float d = DEFAULT_TRANSPARENCY;
        float a = t >= d ? base * (1f - t) / (1f - d) : base + (255 - base) * (d - t) / d;
        return Math.max(0, Math.min(255, Math.round(a)));
    }

    @Override
    protected void onDraw(Canvas canvas) {
        if (gamepadInUse && !editing) return;
        if (editing && gridVisible) drawGrid(canvas);
        // The switch.
        useTransparency(transparencyOf(TOGGLE_KEY));
        float ts = scaleOf(TOGGLE_KEY);
        text.setTextSize(44 * unit * ts);
        canvas.drawCircle(toggleCx, toggleCy, toggleR, shown ? fill : pressedFill);
        canvas.drawCircle(toggleCx, toggleCy, toggleR, stroke);
        canvas.drawText(editing && !inLauncherEditor ? "EDIT" : "V", toggleCx, toggleCy + 15 * unit * ts, text);
        if (inLauncherEditor) outline(canvas, TOGGLE_KEY);
        if (!shown) { useTransparency(DEFAULT_TRANSPARENCY); return; }
        if (editing) {
            for (Button b : buttonList) outline(canvas, b.key);
            outline(canvas, DPAD_KEY);
            outline(canvas, LEFT_KEY);
            outline(canvas, RIGHT_KEY);
        }
        for (Button b : buttonList) {
            useTransparency(transparencyOf(b.key));
            float s = scaleOf(b.key);
            text.setTextSize(44 * unit * s);
            iconStroke.setStrokeWidth(7 * unit * s);
            boolean pressed = b.trigger ? (b.bit == LT ? leftTrigger > 0 : rightTrigger > 0) : (buttons & b.bit) != 0;
            Paint p = pressed ? pressedFill : fill;
            if (b.rect != null) {
                canvas.drawRoundRect(b.rect, 20 * unit * s, 20 * unit * s, p);
                canvas.drawRoundRect(b.rect, 20 * unit * s, 20 * unit * s, stroke);
            } else {
                canvas.drawCircle(b.cx, b.cy, b.r, p);
                Paint outline = stroke;
                if (b.outline != 0) {
                    colorStroke.setColor(b.outline);
                    colorStroke.setAlpha(alphaAt(Color.alpha(b.outline), currentTransparency));
                    outline = colorStroke;
                }
                canvas.drawCircle(b.cx, b.cy, b.r, outline);
            }
            if (b.bit == VirtualPad.BACK) drawMenuIcon(canvas, b.cx, b.cy, b.r);
            else if (b.bit == VirtualPad.START) drawPowerIcon(canvas, b.cx, b.cy, b.r);
            else canvas.drawText(b.label, b.cx, b.cy + 15 * unit * s, text);
        }
        // D-pad: a cross of four arms.
        useTransparency(transparencyOf(DPAD_KEY));
        float arm = dpadSize / 2, t = dpadSize / 6;
        drawDpadArm(canvas, dpadCx, dpadCy - arm + t, t, VirtualPad.DPAD_UP);
        drawDpadArm(canvas, dpadCx, dpadCy + arm - t, t, VirtualPad.DPAD_DOWN);
        drawDpadArm(canvas, dpadCx - arm + t, dpadCy, t, VirtualPad.DPAD_LEFT);
        drawDpadArm(canvas, dpadCx + arm - t, dpadCy, t, VirtualPad.DPAD_RIGHT);
        // Touch mode has a floating left stick and an invisible swipe-to-look zone.
        // The editor always shows both original sticks so their saved layout stays editable.
        if (!touchMode || editing || leftStickPointer >= 0) {
            useTransparency(transparencyOf(LEFT_KEY));
            drawStick(canvas, leftBaseX, leftBaseY, leftKnobX, leftKnobY, leftRadius, leftStickPointer >= 0);
        }
        if (!touchMode || editing) {
            useTransparency(transparencyOf(RIGHT_KEY));
            drawStick(canvas, rightBaseX, rightBaseY, rightKnobX, rightKnobY, rightRadius, rightStickPointer >= 0);
        }
        useTransparency(DEFAULT_TRANSPARENCY);
    }

    /** The edit mode's outline of an element: yellow, or blue when it's the selected one. */
    private void outline(Canvas canvas, String key) {
        Paint p = key.equals(selected) ? selectedStroke : editStroke;
        Button b = findKey(key);
        if (b != null) {
            if (b.rect != null) canvas.drawRoundRect(b.rect, 20 * unit, 20 * unit, p);
            else canvas.drawCircle(b.cx, b.cy, b.r, p);
        } else if (DPAD_KEY.equals(key)) {
            canvas.drawRect(dpadRect, p);
        } else if (LEFT_KEY.equals(key)) {
            canvas.drawCircle(leftBaseX, leftBaseY, leftRadius, p);
        } else if (RIGHT_KEY.equals(key)) {
            canvas.drawCircle(rightBaseX, rightBaseY, rightRadius, p);
        } else if (TOGGLE_KEY.equals(key)) {
            canvas.drawCircle(toggleCx, toggleCy, toggleR, p);
        }
    }

    // Back: three bars (a "menu" icon).
    private void drawMenuIcon(Canvas canvas, float cx, float cy, float r) {
        float half = r * 0.42f, gap = r * 0.28f;
        for (int i = -1; i <= 1; i++) {
            canvas.drawLine(cx - half, cy + i * gap, cx + half, cy + i * gap, iconStroke);
        }
    }

    // Start: the power symbol, a ring open at the top with a bar through the gap.
    private void drawPowerIcon(Canvas canvas, float cx, float cy, float r) {
        float ring = r * 0.42f;
        iconOval.set(cx - ring, cy - ring + r * 0.05f, cx + ring, cy + ring + r * 0.05f);
        canvas.drawArc(iconOval, -60, 300, false, iconStroke);
        canvas.drawLine(cx, cy - r * 0.55f, cx, cy - r * 0.08f, iconStroke);
    }

    private void drawDpadArm(Canvas canvas, float cx, float cy, float t, int bit) {
        canvas.drawCircle(cx, cy, t, (buttons & bit) != 0 ? pressedFill : fill);
        canvas.drawCircle(cx, cy, t, stroke);
        // An arrow pointing the arm's way, so the four don't look alike.
        float dx = 0, dy = 0;
        if (bit == VirtualPad.DPAD_UP) dy = -1;
        else if (bit == VirtualPad.DPAD_DOWN) dy = 1;
        else if (bit == VirtualPad.DPAD_LEFT) dx = -1;
        else dx = 1;
        float tip = t * 0.45f, back = t * 0.25f, half = t * 0.38f;
        arrow.reset();
        arrow.moveTo(cx + dx * tip, cy + dy * tip);
        arrow.lineTo(cx - dx * back - dy * half, cy - dy * back + dx * half);
        arrow.lineTo(cx - dx * back + dy * half, cy - dy * back - dx * half);
        arrow.close();
        canvas.drawPath(arrow, arrowFill);
    }

    private void drawStick(Canvas canvas, float baseX, float baseY, float knobX, float knobY, float radius, boolean held) {
        float knob = radius * 90f / 160f;
        canvas.drawCircle(baseX, baseY, radius, fill);
        canvas.drawCircle(baseX, baseY, radius, stroke);
        canvas.drawCircle(knobX, knobY, knob, held ? pressedFill : fill);
        canvas.drawCircle(knobX, knobY, knob, stroke);
    }

    private void drawGrid(Canvas canvas) {
        float step = 24 * getResources().getDisplayMetrics().density;
        for (float x = step; x < getWidth(); x += step) canvas.drawLine(x, 0, x, getHeight(), gridPaint);
        for (float y = step; y < getHeight(); y += step) canvas.drawLine(0, y, getWidth(), y, gridPaint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        int action = event.getActionMasked();
        int index = event.getActionIndex();
        int id = event.getPointerId(index);
        if (id >= MAX_POINTERS) return false;
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = event.getX(index), y = event.getY(index);
                if (gamepadInUse) { // the first touch only brings the pad back
                    gamepadInUse = false;
                    invalidate();
                    return true;
                }
                // In the launcher's editor V is an element like the others (dragged, sized).
                if (!inLauncherEditor && Math.hypot(x - toggleCx, y - toggleCy) <= toggleR * 1.3f) {
                    element[id] = TOGGLE;
                    toggleDownTime = event.getEventTime();
                    return true;
                }
                if (!shown) return false;
                element[id] = editing ? pickDrag(x, y, id) : pick(x, y, id);
                if (element[id] == NONE) {
                    if (inLauncherEditor) select(null); // a touch on empty space closes the element's card
                    return event.getPointerCount() > 1; // keep the gesture if we hold others
                }
                return true;
            }
            case MotionEvent.ACTION_MOVE:
                for (int i = 0; i < event.getPointerCount(); i++) {
                    int pid = event.getPointerId(i);
                    if (pid >= MAX_POINTERS) continue;
                    if (element[pid] == LEFT_STICK || element[pid] == RIGHT_STICK) moveStick(pid, event.getX(i), event.getY(i));
                    else if (element[pid] == LOOK_SWIPE) moveLook(pid, event.getX(i), event.getY(i), event.getEventTime());
                    else if (element[pid] == DPAD) moveDpad(pid, event.getX(i), event.getY(i));
                    else if (element[pid] == DRAG) drag(pid, event.getX(i), event.getY(i));
                }
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL:
                if (action == MotionEvent.ACTION_CANCEL) {
                    for (int i = 0; i < MAX_POINTERS; i++) release(i);
                } else {
                    if (element[id] == TOGGLE && event.getEventTime() - toggleDownTime >= EDIT_HOLD_MS) {
                        editing = !editing;
                        if (!editing) savePositions();
                        element[id] = NONE;
                        invalidate();
                        return true;
                    }
                    // A touch that didn't move selects the element (the launcher's editor shows its card).
                    if (element[id] == DRAG && inLauncherEditor && !moved[id]) select(dragTarget[id]);
                    release(id);
                }
                return true;
            default:
                return false;
        }
    }

    private int pick(float x, float y, int id) {
        for (Button b : buttonList) {
            if (b.hit(x, y)) {
                bit[id] = b.bit;
                if (b.bit == LT) leftTrigger = 1; else if (b.bit == RT) rightTrigger = 1; else buttons |= b.bit;
                send();
                tick();
                return BUTTON;
            }
        }
        if (dpadRect.contains(x, y)) {
            bit[id] = dpadBits(x, y);
            buttons |= bit[id];
            send();
            tick();
            return DPAD;
        }
        // In touch mode, any unused space on the left starts a floating movement stick,
        // and unused space on the right is a relative look surface. Buttons have priority.
        if (touchMode) {
            if (x < getWidth() * 0.5f && leftStickPointer < 0) {
                savedLeftBaseX = leftBaseX;
                savedLeftBaseY = leftBaseY;
                leftBaseX = leftKnobX = x;
                leftBaseY = leftKnobY = y;
                leftStickPointer = id;
                moveStick(id, x, y);
                return LEFT_STICK;
            }
            if (x >= getWidth() * 0.5f && rightStickPointer < 0) {
                rightStickPointer = id;
                lastLookX = x;
                lastLookY = y;
                lastLookTime = android.os.SystemClock.uptimeMillis();
                rightX = rightY = 0;
                send();
                return LOOK_SWIPE;
            }
            return NONE;
        }
        if (leftStickPointer < 0 && Math.hypot(x - leftBaseX, y - leftBaseY) <= leftRadius * 1.5f) {
            leftStickPointer = id;
            moveStick(id, x, y);
            return LEFT_STICK;
        }
        if (rightStickPointer < 0 && Math.hypot(x - rightBaseX, y - rightBaseY) <= rightRadius * 1.5f) {
            rightStickPointer = id;
            moveStick(id, x, y);
            return RIGHT_STICK;
        }
        return NONE;
    }

    private int pickDrag(float x, float y, int id) {
        String target = null; float cx = 0, cy = 0;
        if (inLauncherEditor && Math.hypot(x - toggleCx, y - toggleCy) <= toggleR * 1.3f) { target = TOGGLE_KEY; cx = toggleCx; cy = toggleCy; }
        if (target == null) for (Button b : buttonList) if (b.hit(x, y)) { target = b.key; cx = b.cx; cy = b.cy; break; }
        if (target == null && dpadRect.contains(x, y)) { target = DPAD_KEY; cx = dpadCx; cy = dpadCy; }
        if (target == null && Math.hypot(x - leftBaseX, y - leftBaseY) <= leftRadius) { target = LEFT_KEY; cx = leftBaseX; cy = leftBaseY; }
        if (target == null && Math.hypot(x - rightBaseX, y - rightBaseY) <= rightRadius) { target = RIGHT_KEY; cx = rightBaseX; cy = rightBaseY; }
        if (target == null) return NONE;
        dragTarget[id] = target; dragDx[id] = cx - x; dragDy[id] = cy - y;
        downX[id] = x; downY[id] = y; moved[id] = false;
        return DRAG;
    }

    private void drag(int id, float x, float y) {
        if (!moved[id]) {
            float slop = android.view.ViewConfiguration.get(getContext()).getScaledTouchSlop();
            if (Math.hypot(x - downX[id], y - downY[id]) < slop) return; // not a drag yet (maybe a tap)
            moved[id] = true;
        }
        float cx = Math.max(0, Math.min(getWidth(), x + dragDx[id])), cy = Math.max(0, Math.min(getHeight(), y + dragDy[id]));
        String t = dragTarget[id];
        Button b = t != null ? findKey(t) : null;
        if (b != null) moveButton(b, cx, cy);
        else if (DPAD_KEY.equals(t)) { dpadCx = cx; dpadCy = cy; dpadRect.set(cx - dpadSize / 2, cy - dpadSize / 2, cx + dpadSize / 2, cy + dpadSize / 2); }
        else if (LEFT_KEY.equals(t)) { leftBaseX = cx; leftBaseY = cy; leftKnobX = cx; leftKnobY = cy; }
        else if (RIGHT_KEY.equals(t)) { rightBaseX = cx; rightBaseY = cy; rightKnobX = cx; rightKnobY = cy; }
        else if (TOGGLE_KEY.equals(t)) { toggleCx = cx; toggleCy = cy; }
        if (t != null && t.equals(selected) && listener != null) listener.onSelected(t, cx, cy);
        invalidate();
    }

    private int dpadBits(float x, float y) {
        float dx = (x - dpadCx) / (dpadSize / 2), dy = (y - dpadCy) / (dpadSize / 2);
        int bits = 0;
        if (dy < -0.3f) bits |= VirtualPad.DPAD_UP;
        if (dy > 0.3f) bits |= VirtualPad.DPAD_DOWN;
        if (dx < -0.3f) bits |= VirtualPad.DPAD_LEFT;
        if (dx > 0.3f) bits |= VirtualPad.DPAD_RIGHT;
        return bits;
    }

    private void moveDpad(int id, float x, float y) {
        int bits = dpadBits(x, y);
        if (bits == bit[id]) return;
        buttons = (buttons & ~bit[id]) | bits;
        bit[id] = bits;
        send();
    }

    private void moveStick(int id, float x, float y) {
        boolean left = element[id] == LEFT_STICK || id == leftStickPointer;
        float baseX = left ? leftBaseX : rightBaseX, baseY = left ? leftBaseY : rightBaseY;
        float dx = x - baseX, dy = y - baseY;
        float len = (float) Math.hypot(dx, dy);
        float max = left ? leftRadius : rightRadius;
        if (len > max) { dx *= max / len; dy *= max / len; len = max; }
        // A small dead zone, then linear.
        float dead = 0.1f, mag = len / max;
        float scale = mag <= dead ? 0 : (mag - dead) / (1 - dead) / Math.max(mag, 1e-3f);
        float vx = dx / max * scale, vy = -dy / max * scale;
        if (left) { leftX = vx; leftY = vy; leftKnobX = baseX + dx; leftKnobY = baseY + dy; }
        else { rightX = vx; rightY = vy; rightKnobX = baseX + dx; rightKnobY = baseY + dy; }
        send();
    }

    /** Convert swipe velocity, not displacement from the first contact, to right-stick axes.
     * A still finger therefore cannot keep turning the camera. The game continues to consume
     * ordinary Xbox right-stick values; no mouse integration or game-specific patches needed.
     */
    private void moveLook(int id, float x, float y, long eventTime) {
        if (id != rightStickPointer) return;
        float dx = x - lastLookX, dy = y - lastLookY;
        long dt = Math.max(1, eventTime - lastLookTime);
        lastLookX = x;
        lastLookY = y;
        lastLookTime = eventTime;
        if (dx == 0 && dy == 0) return;
        float fullSpeed = Math.max(240f, getWidth() * 0.32f); // px/second for full stick deflection
        // Use the original swipe-to-stick mapping; camera sensitivity is configured in-game.
        float gain = TOUCH_LOOK_BOOST * 1000f / (dt * fullSpeed);
        rightX = Math.max(-1f, Math.min(1f, dx * gain));
        rightY = Math.max(-1f, Math.min(1f, -dy * gain)); // Xbox Y axis is up-positive
        send();
        removeCallbacks(stopLook);
        postDelayed(stopLook, LOOK_IDLE_MS);
    }

    private void release(int id) {
        switch (element[id]) {
            case LEFT_STICK:
                leftStickPointer = -1; leftX = leftY = 0;
                if (touchMode && !editing) {
                    leftBaseX = savedLeftBaseX;
                    leftBaseY = savedLeftBaseY;
                }
                leftKnobX = leftBaseX; leftKnobY = leftBaseY;
                break;
            case RIGHT_STICK: rightStickPointer = -1; rightX = rightY = 0; rightKnobX = rightBaseX; rightKnobY = rightBaseY; break;
            case LOOK_SWIPE:
                removeCallbacks(stopLook);
                rightStickPointer = -1;
                rightX = rightY = 0;
                break;
            case DPAD: buttons &= ~bit[id]; break;
            case BUTTON:
                if (bit[id] == LT) leftTrigger = 0; else if (bit[id] == RT) rightTrigger = 0; else buttons &= ~bit[id];
                break;
            case DRAG:
                dragTarget[id] = null;
                break;
            case TOGGLE:
                shown = !shown;
                if (!shown) { // drop everything held
                    for (int i = 0; i < MAX_POINTERS; i++) if (i != id) release(i);
                    buttons = 0; leftX = leftY = rightX = rightY = leftTrigger = rightTrigger = 0;
                }
                break;
            default: break;
        }
        element[id] = NONE;
        send();
    }

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(stopLook);
        for (int i = 0; i < MAX_POINTERS; i++) if (element[i] != NONE) release(i);
        super.onDetachedFromWindow();
    }

    private void send() {
        if (sendsToGame) VirtualPad.nativeSetState(buttons, leftX, leftY, rightX, rightY, leftTrigger, rightTrigger);
        // awrecomp: a stick drag sends ~120 events/s, and each full-screen redraw makes SurfaceFlinger
        // recompose on the GPU the game saturates (200-500 ms present stalls, 2026-12-06). Buttons
        // redraw at once; stick movement at most 10 times a second.
        if (buttons != drawnButtons || !sendsToGame) {
            drawnButtons = buttons;
            invalidate();
        } else if (!redrawPending) {
            redrawPending = true;
            postDelayed(redraw, 100);
        }
    }

    private int drawnButtons;
    private boolean redrawPending;
    private final Runnable redraw = () -> {
        redrawPending = false;
        invalidate();
    };

    // ---------------------------------------------------------------- the launcher's editor

    /** False in the launcher's layout editor: no game is running to receive the state. */
    boolean sendsToGame = true;
    /** The launcher's editor: V is dragged and sized like the rest, and a tap selects an element. */
    boolean inLauncherEditor;
    private boolean gridVisible;
    private String selected;

    /** Told which element was tapped (null: none), and where its centre is now. */
    interface EditorListener {
        void onSelected(String key, float cx, float cy);
    }

    private EditorListener listener;

    void setEditorListener(EditorListener l) {
        listener = l;
    }

    private void select(String key) {
        selected = key;
        if (listener != null) {
            float[] c = key != null ? centreOf(key) : new float[] { 0, 0 };
            listener.onSelected(key, c[0], c[1]);
        }
        invalidate();
    }

    /** Clears the selection (the card was closed). */
    void clearSelection() {
        selected = null;
        invalidate();
    }

    private float[] centreOf(String key) {
        Button b = findKey(key);
        if (b != null) return new float[] { b.cx, b.cy };
        if (DPAD_KEY.equals(key)) return new float[] { dpadCx, dpadCy };
        if (LEFT_KEY.equals(key)) return new float[] { leftBaseX, leftBaseY };
        if (RIGHT_KEY.equals(key)) return new float[] { rightBaseX, rightBaseY };
        return new float[] { toggleCx, toggleCy };
    }

    /** The button's label for an element key ("A", "LB", ...), or null for the D-pad, sticks and V. */
    String buttonLabel(String key) {
        Button b = findKey(key);
        if (b == null) return null;
        if (b.bit == VirtualPad.LEFT_THUMB) return "L3";
        if (b.bit == VirtualPad.RIGHT_THUMB) return "R3";
        return b.label;
    }

    float scaleOf(String key) {
        Float s = scales.get(key);
        return s != null ? s : 1f;
    }

    float transparencyOf(String key) {
        Float t = transparencies.get(key);
        return t != null ? t : DEFAULT_TRANSPARENCY;
    }

    void setScale(String key, float s) {
        scales.put(key, Math.max(MIN_SCALE, Math.min(MAX_SCALE, s)));
        applySizes();
        invalidate();
    }

    void setTransparency(String key, float t) {
        transparencies.put(key, Math.max(0f, Math.min(1f, t)));
        invalidate();
    }

    /** One transparency for every element. */
    void setTransparencyAll(float t) {
        for (String key : keys()) transparencies.put(key, Math.max(0f, Math.min(1f, t)));
        invalidate();
    }

    /** Grid lines over the editor (editor-only, nothing snaps to them). */
    void setGridVisible(boolean on) {
        gridVisible = on;
        invalidate();
    }

    /** The editor: starts in edit mode. */
    void startEditing() {
        editing = true;
        shown = true;
        invalidate();
    }

    /** Leaves edit mode, keeping the positions, sizes and opacities. */
    void finishEditing() {
        if (editing) {
            editing = false;
            savePositions();
        }
        invalidate();
    }

    /** Back to the default layout (positions, sizes and opacities are forgotten). */
    void resetLayout() {
        prefs.edit().clear().apply();
        selected = null;
        onSizeChanged(getWidth(), getHeight(), getWidth(), getHeight());
        if (listener != null) listener.onSelected(null, 0, 0);
        invalidate();
    }
}
