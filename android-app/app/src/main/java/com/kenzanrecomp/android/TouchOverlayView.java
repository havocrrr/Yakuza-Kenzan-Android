package com.kenzanrecomp.android;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * Full multi-touch DualShock 3 virtual controller overlay layered above SDL2 surface.
 * Matches exact CELL_PAD_CTRL_* bitmask values in engine/libs/input/cellPad.h.
 */
public class TouchOverlayView extends View {
    // CELL_PAD_CTRL_* bitmask constants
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

    private static class TouchBtn {
        final String label;
        final int mask;
        final int accentColor;
        final boolean isPill;
        final boolean isSpecialMenu;
        final boolean isSpecialToggle;
        float cx, cy, r;
        final RectF rect = new RectF();
        boolean pressed;

        TouchBtn(String label, int mask, int accentColor, boolean isPill,
                 boolean isSpecialMenu, boolean isSpecialToggle) {
            this.label = label;
            this.mask = mask;
            this.accentColor = accentColor;
            this.isPill = isPill;
            this.isSpecialMenu = isSpecialMenu;
            this.isSpecialToggle = isSpecialToggle;
        }

        boolean hit(float x, float y) {
            if (isPill) {
                return rect.contains(x, y);
            }
            float dx = x - cx;
            float dy = y - cy;
            float hitR = r * 1.18f;
            return (dx * dx + dy * dy) <= (hitR * hitR);
        }
    }

    private final List<TouchBtn> buttons = new ArrayList<>();
    private final Paint fillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint strokePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private boolean touchControlsVisible = true;

    // Analog stick geometry & state
    private float lsCx, lsCy, lsR, lsNubX, lsNubY;
    private float rsCx, rsCy, rsR, rsNubX, rsNubY;
    private int lsPointerId = -1;
    private int rsPointerId = -1;

    private int lastSentButtons = 0;
    private int lastLx = 0, lastLy = 0, lastRx = 0, lastRy = 0;
    private int lastL2 = 0, lastR2 = 0;

    // Per-pointer button tracking so multi-touch never drops presses
    private final int maxPointers = 16;
    private final TouchBtn[] pointerBtn = new TouchBtn[maxPointers];

    private final TouchBtn menuBtn = new TouchBtn("MENU", 0, Color.parseColor("#FFB300"), true, true, false);
    private final TouchBtn toggleBtn = new TouchBtn("HIDE TOUCH", 0, Color.parseColor("#90A4AE"), true, false, true);

    public TouchOverlayView(Context context) {
        super(context);
        strokePaint.setStyle(Paint.Style.STROKE);
        strokePaint.setStrokeWidth(3f);
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setFakeBoldText(true);
        buildButtons();
    }

    private void buildButtons() {
        buttons.clear();
        // Shoulders & triggers
        buttons.add(new TouchBtn("L2", BTN_L2, Color.parseColor("#B0BEC5"), true, false, false));
        buttons.add(new TouchBtn("L1", BTN_L1, Color.parseColor("#CFD8DC"), true, false, false));
        buttons.add(new TouchBtn("R2", BTN_R2, Color.parseColor("#B0BEC5"), true, false, false));
        buttons.add(new TouchBtn("R1", BTN_R1, Color.parseColor("#CFD8DC"), true, false, false));

        // D-Pad
        buttons.add(new TouchBtn("▲", BTN_UP, Color.WHITE, false, false, false));
        buttons.add(new TouchBtn("▼", BTN_DOWN, Color.WHITE, false, false, false));
        buttons.add(new TouchBtn("◄", BTN_LEFT, Color.WHITE, false, false, false));
        buttons.add(new TouchBtn("►", BTN_RIGHT, Color.WHITE, false, false, false));

        // Face buttons (PlayStation colors)
        buttons.add(new TouchBtn("△", BTN_TRIANGLE, Color.parseColor("#4CAF50"), false, false, false));
        buttons.add(new TouchBtn("○", BTN_CIRCLE, Color.parseColor("#E53935"), false, false, false));
        buttons.add(new TouchBtn("✕", BTN_CROSS, Color.parseColor("#42A5F5"), false, false, false));
        buttons.add(new TouchBtn("□", BTN_SQUARE, Color.parseColor("#EC407A"), false, false, false));

        // L3 / R3 / SELECT / START
        buttons.add(new TouchBtn("L3", BTN_L3, Color.parseColor("#B0BEC5"), true, false, false));
        buttons.add(new TouchBtn("R3", BTN_R3, Color.parseColor("#B0BEC5"), true, false, false));
        buttons.add(new TouchBtn("SELECT", BTN_SELECT, Color.parseColor("#CFD8DC"), true, false, false));
        buttons.add(new TouchBtn("START", BTN_START, Color.parseColor("#CFD8DC"), true, false, false));

        buttons.add(menuBtn);
        buttons.add(toggleBtn);
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        if (w <= 0 || h <= 0) return;

        float unit = Math.min(w, h);
        float btnR = unit * 0.068f;
        float dpadR = unit * 0.056f;
        float dpadSpread = dpadR * 1.9f;
        float faceSpread = btnR * 1.85f;
        float marginX = w * 0.045f;
        float pillH = unit * 0.075f;
        float pillW = unit * 0.17f;

        // Top utility pills
        float topY = unit * 0.03f;
        toggleBtn.rect.set(w * 0.50f + unit * 0.01f, topY, w * 0.50f + unit * 0.25f, topY + pillH * 0.85f);
        menuBtn.rect.set(w * 0.50f - unit * 0.20f, topY, w * 0.50f - unit * 0.01f, topY + pillH * 0.85f);

        // L2 / L1 top-left, R2 / R1 top-right
        findBtn("L2").rect.set(marginX, topY, marginX + pillW, topY + pillH);
        findBtn("L1").rect.set(marginX, topY + pillH + unit * 0.02f, marginX + pillW, topY + pillH * 2 + unit * 0.02f);

        findBtn("R2").rect.set(w - marginX - pillW, topY, w - marginX, topY + pillH);
        findBtn("R1").rect.set(w - marginX - pillW, topY + pillH + unit * 0.02f, w - marginX, topY + pillH * 2 + unit * 0.02f);

        // D-Pad (middle-left)
        float dpadCx = marginX + dpadSpread * 1.05f;
        float dpadCy = h * 0.48f;
        placeCircle("▲", dpadCx, dpadCy - dpadSpread, dpadR);
        placeCircle("▼", dpadCx, dpadCy + dpadSpread, dpadR);
        placeCircle("◄", dpadCx - dpadSpread, dpadCy, dpadR);
        placeCircle("►", dpadCx + dpadSpread, dpadCy, dpadR);

        // Left Analog Stick (bottom-left)
        lsR = unit * 0.135f;
        lsCx = marginX + lsR * 1.35f;
        lsCy = h - lsR * 1.15f;
        lsNubX = lsCx;
        lsNubY = lsCy;

        // Face Buttons (middle-right)
        float faceCx = w - marginX - faceSpread * 1.05f;
        float faceCy = h * 0.48f;
        placeCircle("△", faceCx, faceCy - faceSpread, btnR);
        placeCircle("✕", faceCx, faceCy + faceSpread, btnR);
        placeCircle("□", faceCx - faceSpread, faceCy, btnR);
        placeCircle("○", faceCx + faceSpread, faceCy, btnR);

        // Right Analog Stick (bottom-right)
        rsR = unit * 0.135f;
        rsCx = w - marginX - rsR * 1.35f;
        rsCy = h - rsR * 1.15f;
        rsNubX = rsCx;
        rsNubY = rsCy;

        // Bottom center SELECT / START and L3 / R3
        float botY = h - pillH - unit * 0.03f;
        float smW = unit * 0.16f;
        findBtn("SELECT").rect.set(w * 0.50f - smW - unit * 0.02f, botY, w * 0.50f - unit * 0.02f, botY + pillH * 0.8f);
        findBtn("START").rect.set(w * 0.50f + unit * 0.02f, botY, w * 0.50f + smW + unit * 0.02f, botY + pillH * 0.8f);

        float l3W = unit * 0.11f;
        findBtn("L3").rect.set(lsCx + lsR + unit * 0.03f, h - pillH * 0.9f - unit * 0.03f,
                lsCx + lsR + unit * 0.03f + l3W, h - unit * 0.03f);
        findBtn("R3").rect.set(rsCx - rsR - unit * 0.03f - l3W, h - pillH * 0.9f - unit * 0.03f,
                rsCx - rsR - unit * 0.03f, h - unit * 0.03f);
    }

    private TouchBtn findBtn(String label) {
        for (TouchBtn b : buttons) {
            if (b.label.equals(label)) return b;
        }
        throw new IllegalStateException("Missing button: " + label);
    }

    private void placeCircle(String label, float cx, float cy, float r) {
        TouchBtn b = findBtn(label);
        b.cx = cx;
        b.cy = cy;
        b.r = r;
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float unit = Math.min(getWidth(), getHeight());

        if (touchControlsVisible) {
            drawStick(canvas, lsCx, lsCy, lsR, lsNubX, lsNubY, "L");
            drawStick(canvas, rsCx, rsCy, rsR, rsNubX, rsNubY, "R");
        }

        for (TouchBtn b : buttons) {
            if (!touchControlsVisible && !b.isSpecialToggle && !b.isSpecialMenu) continue;
            if (b.isPill) {
                float rad = b.rect.height() * 0.35f;
                fillPaint.setColor(b.pressed ? Color.argb(170, 229, 57, 53) : Color.argb(85, 24, 24, 30));
                canvas.drawRoundRect(b.rect, rad, rad, fillPaint);
                strokePaint.setColor(b.pressed ? b.accentColor : Color.argb(140, Color.red(b.accentColor),
                        Color.green(b.accentColor), Color.blue(b.accentColor)));
                canvas.drawRoundRect(b.rect, rad, rad, strokePaint);
                textPaint.setColor(Color.argb(220, 255, 255, 255));
                String drawLabel = b.isSpecialToggle
                        ? (touchControlsVisible ? "HIDE TOUCH" : "SHOW TOUCH")
                        : b.label;
                textPaint.setTextSize(unit * (drawLabel.length() > 3 ? 0.028f : 0.034f));
                canvas.drawText(drawLabel, b.rect.centerX(),
                        b.rect.centerY() - (textPaint.descent() + textPaint.ascent()) * 0.5f, textPaint);
            } else {
                fillPaint.setColor(b.pressed ? Color.argb(160, Color.red(b.accentColor),
                        Color.green(b.accentColor), Color.blue(b.accentColor)) : Color.argb(85, 20, 20, 26));
                canvas.drawCircle(b.cx, b.cy, b.r, fillPaint);
                strokePaint.setColor(Color.argb(b.pressed ? 245 : 165, Color.red(b.accentColor),
                        Color.green(b.accentColor), Color.blue(b.accentColor)));
                canvas.drawCircle(b.cx, b.cy, b.r, strokePaint);
                textPaint.setColor(b.pressed ? Color.WHITE : b.accentColor);
                textPaint.setTextSize(b.r * 0.95f);
                canvas.drawText(b.label, b.cx,
                        b.cy - (textPaint.descent() + textPaint.ascent()) * 0.5f, textPaint);
            }
        }
    }

    private void drawStick(Canvas canvas, float cx, float cy, float r, float nx, float ny, String tag) {
        fillPaint.setColor(Color.argb(65, 20, 20, 28));
        canvas.drawCircle(cx, cy, r, fillPaint);
        strokePaint.setColor(Color.argb(120, 200, 200, 215));
        canvas.drawCircle(cx, cy, r, strokePaint);

        fillPaint.setColor(Color.argb(135, 210, 210, 225));
        canvas.drawCircle(nx, ny, r * 0.42f, fillPaint);
        textPaint.setColor(Color.argb(190, 25, 25, 32));
        textPaint.setTextSize(r * 0.34f);
        canvas.drawText(tag, nx, ny - (textPaint.descent() + textPaint.ascent()) * 0.5f, textPaint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        int action = ev.getActionMasked();
        int idx = ev.getActionIndex();
        int pid = ev.getPointerId(idx);
        boolean consumed = false;

        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = ev.getX(idx);
                float y = ev.getY(idx);
                consumed = handlePointerDown(pid, x, y);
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
                    } else if (mpid >= 0 && mpid < maxPointers && pointerBtn[mpid] != null) {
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

    private boolean handlePointerDown(int pid, float x, float y) {
        // Always check toggle & menu pills first
        if (toggleBtn.hit(x, y)) {
            touchControlsVisible = !touchControlsVisible;
            toggleBtn.pressed = true;
            if (!touchControlsVisible) {
                releaseGameInputsOnly();
            }
            if (pid >= 0 && pid < maxPointers) pointerBtn[pid] = toggleBtn;
            return true;
        }
        if (menuBtn.hit(x, y)) {
            menuBtn.pressed = true;
            try {
                KenzanActivity.nativeToggleOverlayMenu();
            } catch (Throwable ignored) {}
            if (pid >= 0 && pid < maxPointers) pointerBtn[pid] = menuBtn;
            return true;
        }

        if (!touchControlsVisible) return false;

        // Analog sticks
        if (lsPointerId == -1 && dist(x, y, lsCx, lsCy) <= lsR * 1.15f) {
            lsPointerId = pid;
            updateStick(true, x, y);
            return true;
        }
        if (rsPointerId == -1 && dist(x, y, rsCx, rsCy) <= rsR * 1.15f) {
            rsPointerId = pid;
            updateStick(false, x, y);
            return true;
        }

        // Digital buttons
        for (TouchBtn b : buttons) {
            if (b.isSpecialMenu || b.isSpecialToggle) continue;
            if (b.hit(x, y)) {
                b.pressed = true;
                if (pid >= 0 && pid < maxPointers) pointerBtn[pid] = b;
                return true;
            }
        }
        return false;
    }

    private boolean handlePointerUp(int pid) {
        if (pid == lsPointerId) {
            lsPointerId = -1;
            lsNubX = lsCx;
            lsNubY = lsCy;
            return true;
        }
        if (pid == rsPointerId) {
            rsPointerId = -1;
            rsNubX = rsCx;
            rsNubY = rsCy;
            return true;
        }
        if (pid >= 0 && pid < maxPointers && pointerBtn[pid] != null) {
            TouchBtn b = pointerBtn[pid];
            pointerBtn[pid] = null;
            // Only unpress if no other pointer is still holding it
            boolean stillHeld = false;
            for (TouchBtn other : pointerBtn) {
                if (other == b) { stillHeld = true; break; }
            }
            if (!stillHeld) b.pressed = false;
            return true;
        }
        return false;
    }

    private void updateStick(boolean left, float x, float y) {
        float cx = left ? lsCx : rsCx;
        float cy = left ? lsCy : rsCy;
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
        lsNubX = lsCx;
        lsNubY = lsCy;
        rsNubX = rsCx;
        rsNubY = rsCy;
        for (int i = 0; i < maxPointers; i++) {
            if (pointerBtn[i] != null && !pointerBtn[i].isSpecialToggle && !pointerBtn[i].isSpecialMenu) {
                pointerBtn[i].pressed = false;
                pointerBtn[i] = null;
            }
        }
        for (TouchBtn b : buttons) {
            if (!b.isSpecialToggle && !b.isSpecialMenu) b.pressed = false;
        }
    }

    private void clearAll() {
        releaseGameInputsOnly();
        menuBtn.pressed = false;
        toggleBtn.pressed = false;
    }

    private void pushStateToNative() {
        int btns = 0;
        for (TouchBtn b : buttons) {
            if (b.pressed) btns |= b.mask;
        }
        int lx = lsR > 0 ? Math.round(((lsNubX - lsCx) / lsR) * 32767f) : 0;
        int ly = lsR > 0 ? Math.round(((lsNubY - lsCy) / lsR) * 32767f) : 0;
        int rx = rsR > 0 ? Math.round(((rsNubX - rsCx) / rsR) * 32767f) : 0;
        int ry = rsR > 0 ? Math.round(((rsNubY - rsCy) / rsR) * 32767f) : 0;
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
