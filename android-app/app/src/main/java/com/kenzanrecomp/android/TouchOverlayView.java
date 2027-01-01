package com.kenzanrecomp.android;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Modern, customizable multi-touch DualShock 3 controller overlay layered above the SDL2 surface.
 * Features:
 *  - Crisp vector PlayStation symbols (Triangle / Circle / Cross / Square) & sculpted cross D-pad
 *  - Floating analog sticks with directional tilt indicator & 3D concave cap
 *  - D-pad 8-way slide-to-switch & face-button thumb-roll
 *  - Auto-hides game controls and passes touches through when the in-game ImGui overlay is open
 *  - Built-in drag-to-reposition Edit Layout mode persisted to SharedPreferences
 *  - Configurable opacity, scale, floating sticks, haptics, and L3/R3 visibility
 */
public class TouchOverlayView extends View {
    // CELL_PAD_CTRL_* bitmask constants (matches engine/libs/input/cellPad.h)
    private static final int BTN_SELECT   = 1 << 0;
    private static final int BTN_L3       = 1 << 1;
    private static final int BTN_R3       = 1 << 2;
    private static final int BTN_START    = 1 << 3;
    private static final int BTN_UP       = 1 << 4;
    private static final int BTN_RIGHT    = 1 << 5;
    private static final int BTN_DOWN     = 1 << 6;
    private static final int BTN_LEFT     = 1 << 7;
    private static final int BTN_L2       = 1 << 8;
    private static final int BTN_R2       = 1 << 9;
    private static final int BTN_L1       = 1 << 10;
    private static final int BTN_R1       = 1 << 11;
    private static final int BTN_TRIANGLE = 1 << 12;
    private static final int BTN_CIRCLE   = 1 << 13;
    private static final int BTN_CROSS    = 1 << 14;
    private static final int BTN_SQUARE   = 1 << 15;

    // Group IDs for drag-to-reposition Edit Layout mode
    private static final String GRP_LSTICK = "lstick";
    private static final String GRP_RSTICK = "rstick";
    private static final String GRP_DPAD   = "dpad";
    private static final String GRP_FACE   = "face";
    private static final String GRP_LSH    = "lsh";
    private static final String GRP_RSH    = "rsh";
    private static final String GRP_SYS    = "sys";
    private static final String GRP_L3     = "l3";
    private static final String GRP_R3     = "r3";

    private static final int KIND_PILL     = 0;
    private static final int KIND_FACE     = 1;
    private static final int KIND_DPAD     = 2;
    private static final int KIND_UTIL     = 3;

    private static final int UTIL_NONE     = 0;
    private static final int UTIL_MENU     = 1;
    private static final int UTIL_EDIT     = 2;
    private static final int UTIL_TOGGLE   = 3;
    private static final int UTIL_RESET    = 4;

    private static class TouchBtn {
        final String id;
        final String label;
        final int mask;
        final int accentColor;
        final int kind;
        final int utilAction;
        final String group;
        float cx, cy, r;
        final RectF rect = new RectF();
        boolean pressed;

        TouchBtn(String id, String label, int mask, int accentColor, int kind, int utilAction, String group) {
            this.id = id;
            this.label = label;
            this.mask = mask;
            this.accentColor = accentColor;
            this.kind = kind;
            this.utilAction = utilAction;
            this.group = group;
        }

        boolean hit(float x, float y) {
            if (kind == KIND_PILL || kind == KIND_UTIL) {
                float pad = kind == KIND_UTIL ? 6f : 10f;
                return x >= rect.left - pad && x <= rect.right + pad
                        && y >= rect.top - pad && y <= rect.bottom + pad;
            }
            float dx = x - cx;
            float dy = y - cy;
            float hitR = r * 1.22f;
            return (dx * dx + dy * dy) <= (hitR * hitR);
        }
    }

    // Palette
    private static final int COL_CRIMSON   = Color.parseColor("#E53935");
    private static final int COL_GOLD      = Color.parseColor("#E6C07B");
    private static final int COL_TRIANGLE  = Color.parseColor("#4DD0A1");
    private static final int COL_CIRCLE    = Color.parseColor("#FF5C5C");
    private static final int COL_CROSS     = Color.parseColor("#56B6F7");
    private static final int COL_SQUARE    = Color.parseColor("#F48FB1");
    private static final int COL_SHOULDER  = Color.parseColor("#CFD8DC");
    private static final int COL_MUTED     = Color.parseColor("#90A4AE");

    private final List<TouchBtn> buttons = new ArrayList<>();
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint iconPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint editPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path tmpPath = new Path();
    private final RectF tmpRect = new RectF();

    // User preferences
    private boolean touchControlsVisible = true;
    private boolean floatingSticks = true;
    private boolean hapticsEnabled = true;
    private boolean showL3R3 = true;
    private float opacityFactor = 0.72f;
    private float scaleFactor = 1.0f;

    // Runtime state
    private boolean overlayMenuOpen = false;
    private boolean editMode = false;
    private String draggingGroup = null;
    private int dragPointerId = -1;
    private float dragLastX, dragLastY;

    // Normalized group offsets (dx / width, dy / height)
    private final Map<String, float[]> groupOffsets = new HashMap<>();

    // Analog sticks (base rest center + active floating center + nub)
    private float lsBaseCx, lsBaseCy, lsActCx, lsActCy, lsR, lsNubX, lsNubY;
    private float rsBaseCx, rsBaseCy, rsActCx, rsActCy, rsR, rsNubX, rsNubY;
    private int lsPointerId = -1;
    private int rsPointerId = -1;

    // D-pad cluster geometry & active pointer for 8-way slide
    private float dpadCx, dpadCy, dpadRadius;
    private int dpadPointerId = -1;
    private int dpadSlideMask = 0;

    // Face cluster pointer tracking (allows thumb-roll between Triangle/Circle/Cross/Square)
    private final int maxPointers = 16;
    private final TouchBtn[] pointerBtn = new TouchBtn[maxPointers];

    // Utility buttons
    private final TouchBtn menuBtn   = new TouchBtn("MENU", "MENU", 0, COL_GOLD, KIND_UTIL, UTIL_MENU, null);
    private final TouchBtn editBtn   = new TouchBtn("EDIT", "EDIT", 0, COL_SHOULDER, KIND_UTIL, UTIL_EDIT, null);
    private final TouchBtn toggleBtn = new TouchBtn("TOGGLE", "HIDE", 0, COL_MUTED, KIND_UTIL, UTIL_TOGGLE, null);
    private final TouchBtn resetBtn  = new TouchBtn("RESET", "RESET", 0, COL_CRIMSON, KIND_UTIL, UTIL_RESET, null);

    private int lastSentButtons = 0;
    private int lastLx = 0, lastLy = 0, lastRx = 0, lastRy = 0;
    private int lastL2 = 0, lastR2 = 0;

    // Lightweight poll to sync with native overlay open/close state
    private final Runnable overlayPollRunnable = new Runnable() {
        @Override
        public void run() {
            boolean open = false;
            try {
                open = KenzanActivity.nativeIsOverlayMenuOpen();
            } catch (Throwable ignored) {}
            if (open != overlayMenuOpen) {
                overlayMenuOpen = open;
                if (overlayMenuOpen) {
                    editMode = false;
                    draggingGroup = null;
                    releaseGameInputsOnly();
                    pushStateToNative();
                }
                invalidate();
            }
            postDelayed(this, 120);
        }
    };

    public TouchOverlayView(Context context) {
        super(context);
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeCap(Paint.Cap.ROUND);
        strokePaint.setStrokeJoin(Paint.Join.ROUND);

        iconPaint.setStyle(Paint.Style.STROKE);
        iconPaint.setStrokeCap(Paint.Cap.ROUND);
        iconPaint.setStrokeJoin(Paint.Join.ROUND);

        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));

        editPaint.setStyle(Paint.Style.STROKE);
        editPaint.setColor(COL_GOLD);
        editPaint.setStrokeWidth(3f);
        editPaint.setPathEffect(new DashPathEffect(new float[]{12f, 8f}, 0f));

        buildButtons();
        reloadPreferences();
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        removeCallbacks(overlayPollRunnable);
        postDelayed(overlayPollRunnable, 200);
    }

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(overlayPollRunnable);
        super.onDetachedFromWindow();
    }

    public void reloadPreferences() {
        Context ctx = getContext();
        touchControlsVisible = OverlayConfig.isTouchEnabled(ctx);
        floatingSticks = OverlayConfig.isFloatingSticks(ctx);
        hapticsEnabled = OverlayConfig.isHapticsEnabled(ctx);
        showL3R3 = OverlayConfig.isShowL3R3(ctx);
        opacityFactor = OverlayConfig.getTouchOpacity(ctx) / 100f;
        scaleFactor = OverlayConfig.getTouchScale(ctx) / 100f;
        loadGroupOffsets();
        if (getWidth() > 0 && getHeight() > 0) {
            layoutControls(getWidth(), getHeight());
        }
        invalidate();
    }

    private void loadGroupOffsets() {
        groupOffsets.clear();
        SharedPreferences sp = OverlayConfig.touchPrefs(getContext());
        String[] groups = {GRP_LSTICK, GRP_RSTICK, GRP_DPAD, GRP_FACE, GRP_LSH, GRP_RSH, GRP_SYS, GRP_L3, GRP_R3};
        for (String g : groups) {
            float dx = sp.getFloat("layout_" + g + "_dx", 0f);
            float dy = sp.getFloat("layout_" + g + "_dy", 0f);
            groupOffsets.put(g, new float[]{dx, dy});
        }
    }

    private void saveGroupOffsets() {
        SharedPreferences.Editor ed = OverlayConfig.touchPrefs(getContext()).edit();
        for (Map.Entry<String, float[]> e : groupOffsets.entrySet()) {
            ed.putFloat("layout_" + e.getKey() + "_dx", e.getValue()[0]);
            ed.putFloat("layout_" + e.getKey() + "_dy", e.getValue()[1]);
        }
        ed.apply();
    }

    private float[] getOffset(String group) {
        float[] off = groupOffsets.get(group);
        if (off == null) {
            off = new float[]{0f, 0f};
            groupOffsets.put(group, off);
        }
        return off;
    }

    private void buildButtons() {
        buttons.clear();
        // Shoulders & triggers
        buttons.add(new TouchBtn("L2", "L2", BTN_L2, COL_SHOULDER, KIND_PILL, UTIL_NONE, GRP_LSH));
        buttons.add(new TouchBtn("L1", "L1", BTN_L1, COL_SHOULDER, KIND_PILL, UTIL_NONE, GRP_LSH));
        buttons.add(new TouchBtn("R2", "R2", BTN_R2, COL_SHOULDER, KIND_PILL, UTIL_NONE, GRP_RSH));
        buttons.add(new TouchBtn("R1", "R1", BTN_R1, COL_SHOULDER, KIND_PILL, UTIL_NONE, GRP_RSH));

        // D-Pad (drawn as sculpted cross, hit-tested via dpad cluster + individual buttons)
        buttons.add(new TouchBtn("UP",    "▲", BTN_UP,    Color.WHITE, KIND_DPAD, UTIL_NONE, GRP_DPAD));
        buttons.add(new TouchBtn("DOWN",  "▼", BTN_DOWN,  Color.WHITE, KIND_DPAD, UTIL_NONE, GRP_DPAD));
        buttons.add(new TouchBtn("LEFT",  "◄", BTN_LEFT,  Color.WHITE, KIND_DPAD, UTIL_NONE, GRP_DPAD));
        buttons.add(new TouchBtn("RIGHT", "►", BTN_RIGHT, Color.WHITE, KIND_DPAD, UTIL_NONE, GRP_DPAD));

        // Face buttons (vector PlayStation symbols)
        buttons.add(new TouchBtn("TRI", "△", BTN_TRIANGLE, COL_TRIANGLE, KIND_FACE, UTIL_NONE, GRP_FACE));
        buttons.add(new TouchBtn("CIR", "○", BTN_CIRCLE,   COL_CIRCLE,   KIND_FACE, UTIL_NONE, GRP_FACE));
        buttons.add(new TouchBtn("CRO", "✕", BTN_CROSS,    COL_CROSS,    KIND_FACE, UTIL_NONE, GRP_FACE));
        buttons.add(new TouchBtn("SQU", "□", BTN_SQUARE,   COL_SQUARE,   KIND_FACE, UTIL_NONE, GRP_FACE));

        // L3 / R3 / SELECT / START
        buttons.add(new TouchBtn("L3",     "L3",     BTN_L3,     COL_MUTED,    KIND_PILL, UTIL_NONE, GRP_L3));
        buttons.add(new TouchBtn("R3",     "R3",     BTN_R3,     COL_MUTED,    KIND_PILL, UTIL_NONE, GRP_R3));
        buttons.add(new TouchBtn("SELECT", "SELECT", BTN_SELECT, COL_SHOULDER, KIND_PILL, UTIL_NONE, GRP_SYS));
        buttons.add(new TouchBtn("START",  "START",  BTN_START,  COL_SHOULDER, KIND_PILL, UTIL_NONE, GRP_SYS));

        buttons.add(menuBtn);
        buttons.add(editBtn);
        buttons.add(toggleBtn);
        buttons.add(resetBtn);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w > 0 && h > 0) {
            layoutControls(w, h);
        }
    }

    private void layoutControls(int w, int h) {
        float unit = Math.min(w, h);
        float s = scaleFactor;
        float marginX = w * 0.042f;
        float topY = unit * 0.028f;

        // Compact top-center utility bar
        float uH = unit * 0.058f;
        float uGap = unit * 0.014f;
        float menuW = unit * 0.145f;
        float editW = unit * 0.125f;
        float togW  = unit * 0.125f;
        float totalW = menuW + editW + togW + uGap * 2f;
        float startX = (w - totalW) * 0.5f;
        menuBtn.rect.set(startX, topY, startX + menuW, topY + uH);
        editBtn.rect.set(menuBtn.rect.right + uGap, topY, menuBtn.rect.right + uGap + editW, topY + uH);
        toggleBtn.rect.set(editBtn.rect.right + uGap, topY, editBtn.rect.right + uGap + togW, topY + uH);
        resetBtn.rect.set(toggleBtn.rect.left, topY, toggleBtn.rect.right, topY + uH);

        // Shoulders (L2/L1, R2/R1)
        float pillW = unit * 0.165f * s;
        float pillH = unit * 0.072f * s;
        float shGap = unit * 0.018f * s;
        float[] lshOff = getOffset(GRP_LSH);
        float lx0 = marginX + lshOff[0] * w;
        float ly0 = topY + lshOff[1] * h;
        findBtn("L2").rect.set(lx0, ly0, lx0 + pillW, ly0 + pillH);
        findBtn("L1").rect.set(lx0, ly0 + pillH + shGap, lx0 + pillW, ly0 + pillH * 2f + shGap);

        float[] rshOff = getOffset(GRP_RSH);
        float rx0 = w - marginX - pillW + rshOff[0] * w;
        float ry0 = topY + rshOff[1] * h;
        findBtn("R2").rect.set(rx0, ry0, rx0 + pillW, ry0 + pillH);
        findBtn("R1").rect.set(rx0, ry0 + pillH + shGap, rx0 + pillW, ry0 + pillH * 2f + shGap);

        // D-Pad cluster (middle-left)
        float[] dpOff = getOffset(GRP_DPAD);
        float dpadR = unit * 0.056f * s;
        float dpadSpread = dpadR * 1.65f;
        dpadRadius = dpadSpread + dpadR * 0.85f;
        dpadCx = marginX + dpadRadius + unit * 0.015f + dpOff[0] * w;
        dpadCy = h * 0.44f + dpOff[1] * h;
        placeCircle("UP",    dpadCx, dpadCy - dpadSpread, dpadR);
        placeCircle("DOWN",  dpadCx, dpadCy + dpadSpread, dpadR);
        placeCircle("LEFT",  dpadCx - dpadSpread, dpadCy, dpadR);
        placeCircle("RIGHT", dpadCx + dpadSpread, dpadCy, dpadR);

        // Left Analog Stick (bottom-left)
        float[] lsOff = getOffset(GRP_LSTICK);
        lsR = unit * 0.132f * s;
        lsBaseCx = marginX + lsR * 1.38f + lsOff[0] * w;
        lsBaseCy = h - lsR * 1.18f + lsOff[1] * h;
        if (lsPointerId == -1) {
            lsActCx = lsBaseCx;
            lsActCy = lsBaseCy;
            lsNubX = lsBaseCx;
            lsNubY = lsBaseCy;
        }

        // Face Buttons (middle-right)
        float[] fcOff = getOffset(GRP_FACE);
        float btnR = unit * 0.068f * s;
        float faceSpread = btnR * 1.82f;
        float faceCx = w - marginX - faceSpread * 1.05f - btnR * 0.15f + fcOff[0] * w;
        float faceCy = h * 0.44f + fcOff[1] * h;
        placeCircle("TRI", faceCx, faceCy - faceSpread, btnR);
        placeCircle("CRO", faceCx, faceCy + faceSpread, btnR);
        placeCircle("SQU", faceCx - faceSpread, faceCy, btnR);
        placeCircle("CIR", faceCx + faceSpread, faceCy, btnR);

        // Right Analog Stick (bottom-right)
        float[] rsOff = getOffset(GRP_RSTICK);
        rsR = unit * 0.132f * s;
        rsBaseCx = w - marginX - rsR * 1.38f + rsOff[0] * w;
        rsBaseCy = h - rsR * 1.18f + rsOff[1] * h;
        if (rsPointerId == -1) {
            rsActCx = rsBaseCx;
            rsActCy = rsBaseCy;
            rsNubX = rsBaseCx;
            rsNubY = rsBaseCy;
        }

        // SELECT / START (bottom-center)
        float[] sysOff = getOffset(GRP_SYS);
        float sysW = unit * 0.145f * s;
        float sysH = unit * 0.056f * s;
        float sysY = h - sysH - unit * 0.032f + sysOff[1] * h;
        float sysCenter = w * 0.50f + sysOff[0] * w;
        float sysGap = unit * 0.018f * s;
        findBtn("SELECT").rect.set(sysCenter - sysW - sysGap, sysY, sysCenter - sysGap, sysY + sysH);
        findBtn("START").rect.set(sysCenter + sysGap, sysY, sysCenter + sysW + sysGap, sysY + sysH);

        // L3 / R3
        float l3W = unit * 0.095f * s;
        float l3H = unit * 0.056f * s;
        float[] l3Off = getOffset(GRP_L3);
        float l3X = lsBaseCx + lsR + unit * 0.025f + l3Off[0] * w;
        float l3Y = h - l3H - unit * 0.032f + l3Off[1] * h;
        findBtn("L3").rect.set(l3X, l3Y, l3X + l3W, l3Y + l3H);

        float[] r3Off = getOffset(GRP_R3);
        float r3X = rsBaseCx - rsR - unit * 0.025f - l3W + r3Off[0] * w;
        float r3Y = h - l3H - unit * 0.032f + r3Off[1] * h;
        findBtn("R3").rect.set(r3X, r3Y, r3X + l3W, r3Y + l3H);
    }

    private TouchBtn findBtn(String id) {
        for (TouchBtn b : buttons) {
            if (b.id.equals(id)) return b;
        }
        throw new IllegalStateException("Missing button: " + id);
    }

    private void placeCircle(String id, float cx, float cy, float r) {
        TouchBtn b = findBtn(id);
        b.cx = cx;
        b.cy = cy;
        b.r = r;
    }

    private int alphaScaled(int baseAlpha) {
        int a = Math.round(baseAlpha * opacityFactor);
        return Math.max(12, Math.min(255, a));
    }

    private int withAlpha(int color, int alpha) {
        return Color.argb(Math.max(0, Math.min(255, alpha)),
                Color.red(color), Color.green(color), Color.blue(color));
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float unit = Math.min(getWidth(), getHeight());

        // When the in-game ImGui overlay menu is open, hide all game controls so
        // the user has an unobstructed touch surface, showing only a sleek CLOSE MENU pill.
        if (overlayMenuOpen) {
            drawCloseMenuBanner(canvas, unit);
            return;
        }

        // Edit-mode subtle dim & instructions banner
        if (editMode) {
            fillPaint.setColor(Color.argb(95, 10, 12, 18));
            canvas.drawRect(0, 0, getWidth(), getHeight(), fillPaint);
            textPaint.setColor(COL_GOLD);
            textPaint.setTextSize(unit * 0.032f);
            canvas.drawText("EDIT LAYOUT — Drag any control group to move • Tap SAVE when done",
                    getWidth() * 0.5f, menuBtn.rect.bottom + unit * 0.048f, textPaint);
        }

        // Top utility bar
        drawUtilPill(canvas, menuBtn, "MENU", unit, false);
        if (editMode) {
            drawUtilPill(canvas, editBtn, "SAVE", unit, true);
            drawUtilPill(canvas, resetBtn, "RESET", unit, false);
        } else {
            if (touchControlsVisible) {
                drawUtilPill(canvas, editBtn, "EDIT", unit, false);
            }
            drawUtilPill(canvas, toggleBtn, touchControlsVisible ? "HIDE" : "TOUCH", unit, !touchControlsVisible);
        }

        if (!touchControlsVisible && !editMode) return;

        // Analog sticks
        drawStick(canvas, lsActCx, lsActCy, lsR, lsNubX, lsNubY, "L", lsPointerId != -1);
        drawStick(canvas, rsActCx, rsActCy, rsR, rsNubX, rsNubY, "R", rsPointerId != -1);

        // Sculpted cross D-Pad
        drawSculptedDpad(canvas);

        // Face buttons & pills
        for (TouchBtn b : buttons) {
            if (b.kind == KIND_UTIL || b.kind == KIND_DPAD) continue;
            if (!showL3R3 && (GRP_L3.equals(b.group) || GRP_R3.equals(b.group))) continue;
            if (b.kind == KIND_FACE) {
                drawFaceButton(canvas, b);
            } else if (b.kind == KIND_PILL) {
                drawGamePill(canvas, b, unit);
            }
        }

        // Edit-mode dashed group boxes
        if (editMode) {
            drawEditOutlines(canvas);
        }
    }

    private void drawCloseMenuBanner(Canvas canvas, float unit) {
        float w = unit * 0.28f;
        float h = unit * 0.062f;
        float top = unit * 0.024f;
        tmpRect.set((getWidth() - w) * 0.5f, top, (getWidth() + w) * 0.5f, top + h);
        // Sync menuBtn hit area with the banner so tapping it closes the overlay
        menuBtn.rect.set(tmpRect);
        float rad = h * 0.5f;
        fillPaint.setColor(Color.argb(215, 183, 28, 28));
        canvas.drawRoundRect(tmpRect, rad, rad, fillPaint);
        strokePaint.setStrokeWidth(2.5f);
        strokePaint.setColor(Color.argb(235, 255, 215, 150));
        canvas.drawRoundRect(tmpRect, rad, rad, strokePaint);
        textPaint.setColor(Color.WHITE);
        textPaint.setTextSize(unit * 0.029f);
        canvas.drawText("✕  CLOSE MENU", tmpRect.centerX(),
                tmpRect.centerY() - (textPaint.descent() + textPaint.ascent()) * 0.5f, textPaint);
    }

    private void drawUtilPill(Canvas canvas, TouchBtn b, String label, float unit, boolean highlight) {
        float rad = b.rect.height() * 0.5f;
        int bg = b.pressed ? withAlpha(COL_CRIMSON, 210)
                : (highlight ? withAlpha(COL_GOLD, 185) : Color.argb(125, 18, 20, 28));
        fillPaint.setColor(bg);
        canvas.drawRoundRect(b.rect, rad, rad, fillPaint);

        strokePaint.setStrokeWidth(2f);
        strokePaint.setColor(highlight ? COL_GOLD : withAlpha(b.accentColor, b.pressed ? 245 : 145));
        canvas.drawRoundRect(b.rect, rad, rad, strokePaint);

        textPaint.setColor(highlight ? Color.parseColor("#141418") : Color.argb(230, 240, 242, 248));
        textPaint.setTextSize(unit * 0.024f);
        canvas.drawText(label, b.rect.centerX(),
                b.rect.centerY() - (textPaint.descent() + textPaint.ascent()) * 0.5f, textPaint);
    }

    private void drawGamePill(Canvas canvas, TouchBtn b, float unit) {
        float rad = b.rect.height() * 0.42f;
        fillPaint.setColor(b.pressed
                ? withAlpha(COL_CRIMSON, Math.min(235, alphaScaled(245)))
                : Color.argb(alphaScaled(110), 18, 20, 28));
        canvas.drawRoundRect(b.rect, rad, rad, fillPaint);

        strokePaint.setStrokeWidth(b.pressed ? 3f : 2.2f);
        strokePaint.setColor(b.pressed
                ? withAlpha(COL_GOLD, 245)
                : withAlpha(b.accentColor, alphaScaled(165)));
        canvas.drawRoundRect(b.rect, rad, rad, strokePaint);

        textPaint.setColor(b.pressed ? Color.WHITE : withAlpha(Color.WHITE, alphaScaled(230)));
        float sz = b.label.length() > 3 ? unit * 0.023f * scaleFactor : unit * 0.030f * scaleFactor;
        textPaint.setTextSize(sz);
        canvas.drawText(b.label, b.rect.centerX(),
                b.rect.centerY() - (textPaint.descent() + textPaint.ascent()) * 0.5f, textPaint);
    }

    private void drawFaceButton(Canvas canvas, TouchBtn b) {
        // Outer glow when pressed
        if (b.pressed) {
            fillPaint.setColor(withAlpha(b.accentColor, alphaScaled(95)));
            canvas.drawCircle(b.cx, b.cy, b.r * 1.16f, fillPaint);
        }

        // Glass body
        fillPaint.setColor(b.pressed
                ? withAlpha(b.accentColor, Math.min(230, alphaScaled(210)))
                : Color.argb(alphaScaled(125), 18, 20, 28));
        canvas.drawCircle(b.cx, b.cy, b.r, fillPaint);

        // Subtle inner rim
        strokePaint.setStrokeWidth(b.pressed ? 3.5f : 2.4f);
        strokePaint.setColor(withAlpha(b.accentColor, b.pressed ? 255 : alphaScaled(185)));
        canvas.drawCircle(b.cx, b.cy, b.r, strokePaint);

        // Crisp vector PlayStation symbol
        iconPaint.setColor(b.pressed ? Color.WHITE : withAlpha(b.accentColor, alphaScaled(245)));
        iconPaint.setStrokeWidth(Math.max(3.2f, b.r * 0.115f));
        float ir = b.r * 0.42f;
        switch (b.id) {
            case "TRI": {
                tmpPath.reset();
                tmpPath.moveTo(b.cx, b.cy - ir * 1.05f);
                tmpPath.lineTo(b.cx + ir * 0.98f, b.cy + ir * 0.78f);
                tmpPath.lineTo(b.cx - ir * 0.98f, b.cy + ir * 0.78f);
                tmpPath.close();
                canvas.drawPath(tmpPath, iconPaint);
                break;
            }
            case "CIR": {
                canvas.drawCircle(b.cx, b.cy, ir * 0.92f, iconPaint);
                break;
            }
            case "CRO": {
                float d = ir * 0.78f;
                canvas.drawLine(b.cx - d, b.cy - d, b.cx + d, b.cy + d, iconPaint);
                canvas.drawLine(b.cx + d, b.cy - d, b.cx - d, b.cy + d, iconPaint);
                break;
            }
            case "SQU": {
                float d = ir * 0.78f;
                tmpRect.set(b.cx - d, b.cy - d, b.cx + d, b.cy + d);
                canvas.drawRoundRect(tmpRect, d * 0.16f, d * 0.16f, iconPaint);
                break;
            }
        }
    }

    private void drawSculptedDpad(Canvas canvas) {
        TouchBtn up = findBtn("UP");
        TouchBtn dn = findBtn("DOWN");
        TouchBtn lt = findBtn("LEFT");
        TouchBtn rt = findBtn("RIGHT");

        // Soft circular backdrop
        fillPaint.setColor(Color.argb(alphaScaled(60), 14, 16, 24));
        canvas.drawCircle(dpadCx, dpadCy, dpadRadius * 1.02f, fillPaint);
        strokePaint.setStrokeWidth(2f);
        strokePaint.setColor(Color.argb(alphaScaled(85), 200, 210, 225));
        canvas.drawCircle(dpadCx, dpadCy, dpadRadius * 1.02f, strokePaint);

        // Draw 4 directional arms
        float armW = up.r * 1.15f;
        float armL = dpadRadius * 0.92f;
        float corner = armW * 0.28f;

        drawDpadArm(canvas, dpadCx - armW * 0.5f, dpadCy - armL, dpadCx + armW * 0.5f, dpadCy - armW * 0.35f, corner, up.pressed, 0);
        drawDpadArm(canvas, dpadCx - armW * 0.5f, dpadCy + armW * 0.35f, dpadCx + armW * 0.5f, dpadCy + armL, corner, dn.pressed, 1);
        drawDpadArm(canvas, dpadCx - armL, dpadCy - armW * 0.5f, dpadCx - armW * 0.35f, dpadCy + armW * 0.5f, corner, lt.pressed, 2);
        drawDpadArm(canvas, dpadCx + armW * 0.35f, dpadCy - armW * 0.5f, dpadCx + armL, dpadCy + armW * 0.5f, corner, rt.pressed, 3);

        // Center hub dot
        fillPaint.setColor(Color.argb(alphaScaled(110), 30, 34, 46));
        canvas.drawCircle(dpadCx, dpadCy, armW * 0.26f, fillPaint);
    }

    private void drawDpadArm(Canvas canvas, float l, float t, float r, float b, float rad, boolean pressed, int dir) {
        tmpRect.set(l, t, r, b);
        fillPaint.setColor(pressed
                ? withAlpha(COL_CRIMSON, Math.min(235, alphaScaled(240)))
                : Color.argb(alphaScaled(130), 22, 24, 34));
        canvas.drawRoundRect(tmpRect, rad, rad, fillPaint);

        strokePaint.setStrokeWidth(pressed ? 2.8f : 2f);
        strokePaint.setColor(pressed ? COL_GOLD : Color.argb(alphaScaled(160), 210, 218, 232));
        canvas.drawRoundRect(tmpRect, rad, rad, strokePaint);

        // Directional chevron
        float cx = tmpRect.centerX();
        float cy = tmpRect.centerY();
        float sz = Math.min(tmpRect.width(), tmpRect.height()) * 0.24f;
        iconPaint.setColor(pressed ? Color.WHITE : Color.argb(alphaScaled(220), 235, 240, 248));
        iconPaint.setStrokeWidth(Math.max(2.6f, sz * 0.28f));
        tmpPath.reset();
        if (dir == 0) { // UP
            tmpPath.moveTo(cx - sz, cy + sz * 0.4f);
            tmpPath.lineTo(cx, cy - sz * 0.6f);
            tmpPath.lineTo(cx + sz, cy + sz * 0.4f);
        } else if (dir == 1) { // DOWN
            tmpPath.moveTo(cx - sz, cy - sz * 0.4f);
            tmpPath.lineTo(cx, cy + sz * 0.6f);
            tmpPath.lineTo(cx + sz, cy - sz * 0.4f);
        } else if (dir == 2) { // LEFT
            tmpPath.moveTo(cx + sz * 0.4f, cy - sz);
            tmpPath.lineTo(cx - sz * 0.6f, cy);
            tmpPath.lineTo(cx + sz * 0.4f, cy + sz);
        } else { // RIGHT
            tmpPath.moveTo(cx - sz * 0.4f, cy - sz);
            tmpPath.lineTo(cx + sz * 0.6f, cy);
            tmpPath.lineTo(cx - sz * 0.4f, cy + sz);
        }
        canvas.drawPath(tmpPath, iconPaint);
    }

    private void drawStick(Canvas canvas, float cx, float cy, float r, float nx, float ny, String tag, boolean active) {
        // Outer translucent housing
        fillPaint.setColor(Color.argb(alphaScaled(active ? 95 : 68), 16, 18, 26));
        canvas.drawCircle(cx, cy, r, fillPaint);

        strokePaint.setStrokeWidth(active ? 3f : 2.2f);
        strokePaint.setColor(active
                ? withAlpha(COL_CRIMSON, Math.min(240, alphaScaled(240)))
                : Color.argb(alphaScaled(135), 190, 200, 218));
        canvas.drawCircle(cx, cy, r, strokePaint);

        // 4 subtle cardinal ticks inside outer ring
        strokePaint.setStrokeWidth(2f);
        strokePaint.setColor(Color.argb(alphaScaled(95), 210, 218, 232));
        float t1 = r * 0.82f, t2 = r * 0.94f;
        canvas.drawLine(cx, cy - t1, cx, cy - t2, strokePaint);
        canvas.drawLine(cx, cy + t1, cx, cy + t2, strokePaint);
        canvas.drawLine(cx - t1, cy, cx - t2, cy, strokePaint);
        canvas.drawLine(cx + t1, cy, cx + t2, cy, strokePaint);

        // Directional tilt indicator line when deflected
        float dx = nx - cx, dy = ny - cy;
        if (active && (dx * dx + dy * dy) > 16f) {
            strokePaint.setStrokeWidth(4f);
            strokePaint.setColor(withAlpha(COL_CRIMSON, alphaScaled(175)));
            canvas.drawLine(cx, cy, nx, ny, strokePaint);
        }

        // Thumb cap (layered concave look)
        float capR = r * 0.42f;
        fillPaint.setColor(active
                ? Color.argb(Math.min(235, alphaScaled(225)), 48, 52, 66)
                : Color.argb(alphaScaled(165), 36, 40, 52));
        canvas.drawCircle(nx, ny, capR, fillPaint);

        strokePaint.setStrokeWidth(active ? 3f : 2.2f);
        strokePaint.setColor(active ? COL_GOLD : Color.argb(alphaScaled(195), 210, 216, 228));
        canvas.drawCircle(nx, ny, capR, strokePaint);

        // Inner concave ring
        strokePaint.setStrokeWidth(1.5f);
        strokePaint.setColor(Color.argb(alphaScaled(100), 255, 255, 255));
        canvas.drawCircle(nx, ny, capR * 0.68f, strokePaint);

        textPaint.setColor(active ? COL_GOLD : Color.argb(alphaScaled(210), 230, 234, 244));
        textPaint.setTextSize(r * 0.28f);
        canvas.drawText(tag, nx, ny - (textPaint.descent() + textPaint.ascent()) * 0.5f, textPaint);
    }

    private void drawEditOutlines(Canvas canvas) {
        String[] groups = {GRP_LSTICK, GRP_RSTICK, GRP_DPAD, GRP_FACE, GRP_LSH, GRP_RSH, GRP_SYS, GRP_L3, GRP_R3};
        for (String g : groups) {
            if (!showL3R3 && (GRP_L3.equals(g) || GRP_R3.equals(g))) continue;
            RectF box = getGroupBounds(g);
            if (box != null) {
                editPaint.setColor(g.equals(draggingGroup) ? COL_CRIMSON : COL_GOLD);
                canvas.drawRoundRect(box, 16f, 16f, editPaint);
            }
        }
    }

    private RectF getGroupBounds(String g) {
        float pad = 14f;
        if (GRP_LSTICK.equals(g)) {
            return new RectF(lsBaseCx - lsR - pad, lsBaseCy - lsR - pad, lsBaseCx + lsR + pad, lsBaseCy + lsR + pad);
        }
        if (GRP_RSTICK.equals(g)) {
            return new RectF(rsBaseCx - rsR - pad, rsBaseCy - rsR - pad, rsBaseCx + rsR + pad, rsBaseCy + rsR + pad);
        }
        if (GRP_DPAD.equals(g)) {
            return new RectF(dpadCx - dpadRadius - pad, dpadCy - dpadRadius - pad, dpadCx + dpadRadius + pad, dpadCy + dpadRadius + pad);
        }
        RectF r = null;
        for (TouchBtn b : buttons) {
            if (!g.equals(b.group)) continue;
            RectF br = (b.kind == KIND_PILL)
                    ? new RectF(b.rect)
                    : new RectF(b.cx - b.r, b.cy - b.r, b.cx + b.r, b.cy + b.r);
            if (r == null) r = br;
            else r.union(br);
        }
        if (r != null) r.inset(-pad, -pad);
        return r;
    }

    private String hitEditGroup(float x, float y) {
        String[] groups = {GRP_LSTICK, GRP_RSTICK, GRP_DPAD, GRP_FACE, GRP_LSH, GRP_RSH, GRP_SYS, GRP_L3, GRP_R3};
        for (String g : groups) {
            if (!showL3R3 && (GRP_L3.equals(g) || GRP_R3.equals(g))) continue;
            RectF box = getGroupBounds(g);
            if (box != null && box.contains(x, y)) return g;
        }
        return null;
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        int action = ev.getActionMasked();
        int idx = ev.getActionIndex();
        int pid = ev.getPointerId(idx);

        // When ImGui overlay menu is open, only intercept taps on the CLOSE MENU banner;
        // pass every other touch directly through to SDL2/ImGui!
        if (overlayMenuOpen) {
            if (action == MotionEvent.ACTION_DOWN) {
                float x = ev.getX(idx);
                float y = ev.getY(idx);
                if (menuBtn.hit(x, y)) {
                    fireHaptic();
                    try { KenzanActivity.nativeToggleOverlayMenu(); } catch (Throwable ignored) {}
                    return true;
                }
            }
            return false;
        }

        // Layout editing mode
        if (editMode) {
            return handleEditTouch(ev, action, idx, pid);
        }

        boolean consumed = false;
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                consumed = handlePointerDown(pid, ev.getX(idx), ev.getY(idx));
                break;
            }
            case MotionEvent.ACTION_MOVE: {
                for (int i = 0; i < ev.getPointerCount(); i++) {
                    int mpid = ev.getPointerId(i);
                    float x = ev.getX(i);
                    float y = ev.getY(i);
                    if (mpid == lsPointerId) {
                        updateStick(true, x, y);
                        consumed = true;
                    } else if (mpid == rsPointerId) {
                        updateStick(false, x, y);
                        consumed = true;
                    } else if (mpid == dpadPointerId) {
                        updateDpadSlide(x, y);
                        consumed = true;
                    } else if (mpid >= 0 && mpid < maxPointers && pointerBtn[mpid] != null) {
                        // Allow thumb-roll between face buttons
                        TouchBtn cur = pointerBtn[mpid];
                        if (cur.kind == KIND_FACE) {
                            TouchBtn hovered = findFaceButtonAt(x, y);
                            if (hovered != null && hovered != cur) {
                                pointerBtn[mpid] = hovered;
                                refreshButtonPressedStates();
                                fireHaptic();
                            }
                        }
                        consumed = true;
                    }
                }
                break;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL: {
                if (action == MotionEvent.ACTION_CANCEL) {
                    clearAll();
                    consumed = true;
                } else {
                    consumed = handlePointerUp(pid);
                }
                break;
            }
        }

        if (consumed) {
            pushStateToNative();
            invalidate();
        }
        return consumed;
    }

    private boolean handleEditTouch(MotionEvent ev, int action, int idx, int pid) {
        float x = ev.getX(idx);
        float y = ev.getY(idx);
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                if (editBtn.hit(x, y)) {
                    saveGroupOffsets();
                    editMode = false;
                    draggingGroup = null;
                    dragPointerId = -1;
                    fireHaptic();
                    invalidate();
                    return true;
                }
                if (resetBtn.hit(x, y)) {
                    OverlayConfig.resetCustomLayout(getContext());
                    loadGroupOffsets();
                    layoutControls(getWidth(), getHeight());
                    fireHaptic();
                    invalidate();
                    return true;
                }
                if (menuBtn.hit(x, y)) {
                    editMode = false;
                    draggingGroup = null;
                    dragPointerId = -1;
                    try { KenzanActivity.nativeToggleOverlayMenu(); } catch (Throwable ignored) {}
                    invalidate();
                    return true;
                }
                draggingGroup = hitEditGroup(x, y);
                if (draggingGroup != null) {
                    dragPointerId = pid;
                    dragLastX = x;
                    dragLastY = y;
                    fireHaptic();
                    invalidate();
                }
                return true;
            case MotionEvent.ACTION_MOVE:
                if (draggingGroup != null && dragPointerId != -1) {
                    int pIdx = ev.findPointerIndex(dragPointerId);
                    if (pIdx >= 0 && getWidth() > 0 && getHeight() > 0) {
                        float mx = ev.getX(pIdx);
                        float my = ev.getY(pIdx);
                        float[] off = getOffset(draggingGroup);
                        off[0] = Math.max(-0.45f, Math.min(0.45f, off[0] + (mx - dragLastX) / getWidth()));
                        off[1] = Math.max(-0.45f, Math.min(0.45f, off[1] + (my - dragLastY) / getHeight()));
                        dragLastX = mx;
                        dragLastY = my;
                        layoutControls(getWidth(), getHeight());
                        invalidate();
                    }
                }
                return true;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_CANCEL:
                draggingGroup = null;
                dragPointerId = -1;
                invalidate();
                return true;
        }
        return true;
    }

    private boolean handlePointerDown(int pid, float x, float y) {
        // Top utility pills always work
        if (menuBtn.hit(x, y)) {
            menuBtn.pressed = true;
            fireHaptic();
            try { KenzanActivity.nativeToggleOverlayMenu(); } catch (Throwable ignored) {}
            if (pid >= 0 && pid < maxPointers) pointerBtn[pid] = menuBtn;
            return true;
        }
        if (touchControlsVisible && editBtn.hit(x, y)) {
            releaseGameInputsOnly();
            pushStateToNative();
            editMode = true;
            fireHaptic();
            return true;
        }
        if (toggleBtn.hit(x, y)) {
            touchControlsVisible = !touchControlsVisible;
            toggleBtn.pressed = true;
            fireHaptic();
            OverlayConfig.touchPrefs(getContext()).edit()
                    .putBoolean(OverlayConfig.KEY_TOUCH_ENABLED, touchControlsVisible)
                    .apply();
            if (!touchControlsVisible) {
                releaseGameInputsOnly();
            }
            if (pid >= 0 && pid < maxPointers) pointerBtn[pid] = toggleBtn;
            return true;
        }

        if (!touchControlsVisible) return false;

        // Analog sticks (with optional floating center)
        float stickZoneR = floatingSticks ? lsR * 1.45f : lsR * 1.18f;
        if (lsPointerId == -1 && dist(x, y, lsBaseCx, lsBaseCy) <= stickZoneR) {
            lsPointerId = pid;
            if (floatingSticks) {
                lsActCx = x;
                lsActCy = y;
            } else {
                lsActCx = lsBaseCx;
                lsActCy = lsBaseCy;
            }
            updateStick(true, x, y);
            fireHaptic();
            return true;
        }
        float rStickZoneR = floatingSticks ? rsR * 1.45f : rsR * 1.18f;
        if (rsPointerId == -1 && dist(x, y, rsBaseCx, rsBaseCy) <= rStickZoneR) {
            rsPointerId = pid;
            if (floatingSticks) {
                rsActCx = x;
                rsActCy = y;
            } else {
                rsActCx = rsBaseCx;
                rsActCy = rsBaseCy;
            }
            updateStick(false, x, y);
            fireHaptic();
            return true;
        }

        // D-Pad cluster (supports 8-way slide)
        if (dpadPointerId == -1 && dist(x, y, dpadCx, dpadCy) <= dpadRadius * 1.18f) {
            dpadPointerId = pid;
            updateDpadSlide(x, y);
            fireHaptic();
            return true;
        }

        // Digital buttons (face + shoulders + select/start + L3/R3)
        for (TouchBtn b : buttons) {
            if (b.kind == KIND_UTIL || b.kind == KIND_DPAD) continue;
            if (!showL3R3 && (GRP_L3.equals(b.group) || GRP_R3.equals(b.group))) continue;
            if (b.hit(x, y)) {
                b.pressed = true;
                fireHaptic();
                if (pid >= 0 && pid < maxPointers) pointerBtn[pid] = b;
                return true;
            }
        }
        return false;
    }

    private TouchBtn findFaceButtonAt(float x, float y) {
        TouchBtn best = null;
        float bestD = Float.MAX_VALUE;
        for (TouchBtn b : buttons) {
            if (b.kind != KIND_FACE) continue;
            float d = dist(x, y, b.cx, b.cy);
            if (d <= b.r * 1.25f && d < bestD) {
                bestD = d;
                best = b;
            }
        }
        return best;
    }

    private void updateDpadSlide(float x, float y) {
        float dx = x - dpadCx;
        float dy = y - dpadCy;
        float d = (float) Math.hypot(dx, dy);
        int mask = 0;
        if (d >= dpadRadius * 0.18f) {
            double ang = Math.toDegrees(Math.atan2(dy, dx)); // -180..180, 0=right, 90=down
            // 8-way sectors (each cardinal spans +/- 67.5 deg so diagonals overlap naturally)
            if (ang >= -67.5 && ang <= 67.5)   mask |= BTN_RIGHT;
            if (ang >= 22.5 && ang <= 157.5)   mask |= BTN_DOWN;
            if (ang >= 112.5 || ang <= -112.5) mask |= BTN_LEFT;
            if (ang >= -157.5 && ang <= -22.5) mask |= BTN_UP;
        }
        if (mask != dpadSlideMask) {
            dpadSlideMask = mask;
            findBtn("UP").pressed    = (mask & BTN_UP) != 0;
            findBtn("DOWN").pressed  = (mask & BTN_DOWN) != 0;
            findBtn("LEFT").pressed  = (mask & BTN_LEFT) != 0;
            findBtn("RIGHT").pressed = (mask & BTN_RIGHT) != 0;
        }
    }

    private boolean handlePointerUp(int pid) {
        if (pid == lsPointerId) {
            lsPointerId = -1;
            lsActCx = lsBaseCx;
            lsActCy = lsBaseCy;
            lsNubX = lsBaseCx;
            lsNubY = lsBaseCy;
            return true;
        }
        if (pid == rsPointerId) {
            rsPointerId = -1;
            rsActCx = rsBaseCx;
            rsActCy = rsBaseCy;
            rsNubX = rsBaseCx;
            rsNubY = rsBaseCy;
            return true;
        }
        if (pid == dpadPointerId) {
            dpadPointerId = -1;
            dpadSlideMask = 0;
            findBtn("UP").pressed = false;
            findBtn("DOWN").pressed = false;
            findBtn("LEFT").pressed = false;
            findBtn("RIGHT").pressed = false;
            return true;
        }
        if (pid >= 0 && pid < maxPointers && pointerBtn[pid] != null) {
            pointerBtn[pid] = null;
            refreshButtonPressedStates();
            return true;
        }
        return false;
    }

    private void refreshButtonPressedStates() {
        for (TouchBtn b : buttons) {
            if (b.kind == KIND_DPAD) continue;
            b.pressed = false;
        }
        for (TouchBtn held : pointerBtn) {
            if (held != null) held.pressed = true;
        }
    }

    private void updateStick(boolean left, float x, float y) {
        float cx = left ? lsActCx : rsActCx;
        float cy = left ? lsActCy : rsActCy;
        float r = left ? lsR : rsR;
        float dx = x - cx;
        float dy = y - cy;
        float d = (float) Math.hypot(dx, dy);
        if (d > r) {
            dx = dx / d * r;
            dy = dy / d * r;
        }
        if (left) {
            lsNubX = cx + dx;
            lsNubY = cy + dy;
        } else {
            rsNubX = cx + dx;
            rsNubY = cy + dy;
        }
    }

    private void releaseGameInputsOnly() {
        lsPointerId = -1;
        rsPointerId = -1;
        dpadPointerId = -1;
        dpadSlideMask = 0;
        lsActCx = lsBaseCx; lsActCy = lsBaseCy; lsNubX = lsBaseCx; lsNubY = lsBaseCy;
        rsActCx = rsBaseCx; rsActCy = rsBaseCy; rsNubX = rsBaseCx; rsNubY = rsBaseCy;
        for (int i = 0; i < maxPointers; i++) {
            if (pointerBtn[i] != null && pointerBtn[i].kind != KIND_UTIL) {
                pointerBtn[i] = null;
            }
        }
        for (TouchBtn b : buttons) {
            if (b.kind != KIND_UTIL) b.pressed = false;
        }
    }

    private void clearAll() {
        releaseGameInputsOnly();
        menuBtn.pressed = false;
        editBtn.pressed = false;
        toggleBtn.pressed = false;
        resetBtn.pressed = false;
    }

    private void fireHaptic() {
        if (hapticsEnabled) {
            performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP,
                    HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
        }
    }

    private void pushStateToNative() {
        int btns = dpadSlideMask;
        for (TouchBtn b : buttons) {
            if (b.pressed && b.kind != KIND_DPAD) btns |= b.mask;
        }
        int lx = lsR > 0 ? Math.round(((lsNubX - lsActCx) / lsR) * 32767f) : 0;
        int ly = lsR > 0 ? Math.round(((lsNubY - lsActCy) / lsR) * 32767f) : 0;
        int rx = rsR > 0 ? Math.round(((rsNubX - rsActCx) / rsR) * 32767f) : 0;
        int ry = rsR > 0 ? Math.round(((rsNubY - rsActCy) / rsR) * 32767f) : 0;
        int l2 = (btns & BTN_L2) != 0 ? 255 : 0;
        int r2 = (btns & BTN_R2) != 0 ? 255 : 0;

        if (btns != lastSentButtons || lx != lastLx || ly != lastLy ||
                rx != lastRx || ry != lastRy || l2 != lastL2 || r2 != lastR2) {
            lastSentButtons = btns;
            lastLx = lx; lastLy = ly; lastRx = rx; lastRy = ry;
            lastL2 = l2; lastR2 = r2;
            try {
                KenzanActivity.nativeSetTouchPadState(btns, lx, ly, rx, ry, l2, r2);
            } catch (Throwable ignored) {}
        }
    }

    private static float dist(float x1, float y1, float x2, float y2) {
        return (float) Math.hypot(x2 - x1, y2 - y1);
    }
}
