package com.ntrrecomp.engine;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.MotionEvent;
import android.view.View;

/**
 * Interactive visual gamepad diagram for the Controller Mapping screen.
 * Displays a modern controller silhouette with clickable buttons and callout badges
 * showing which DS button is currently bound to each physical input.
 */
final class ControllerDiagramView extends View {

    interface Listener {
        void onPadButtonTapped(String padId);
    }

    private static final String[] PAD_IDS = {
            "lb", "rb", "back", "start",
            "up", "down", "left", "right",
            "north", "east", "south", "west"
    };

    private static final String[] DS_SHORT = {
            "A", "B", "X", "Y", "L", "R", "ST", "SEL", "▲", "▼", "◀", "▶"
    };

    private PadMap padMap = new PadMap();
    private int accent = LauncherLook.ACCENT_ALL;
    private int selectedDs = -1;
    private Listener listener;

    private final Paint bodyPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint bodyStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint stickPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint btnPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint btnStroke = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint pillPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint linePaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint subTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final RectF[] hitRects = new RectF[PAD_IDS.length];
    private final float[] cx = new float[PAD_IDS.length];
    private final float[] cy = new float[PAD_IDS.length];

    ControllerDiagramView(Context ctx) {
        super(ctx);
        for (int i = 0; i < hitRects.length; i++) hitRects[i] = new RectF();
        bodyPaint.setColor(0xFF161F30);
        bodyPaint.setStyle(Paint.Style.FILL);
        bodyStroke.setColor(0xFF2D3B55);
        bodyStroke.setStyle(Paint.Style.STROKE);
        stickPaint.setColor(0xFF0E1420);
        stickPaint.setStyle(Paint.Style.FILL);
        textPaint.setTypeface(Typeface.create(Typeface.DEFAULT, Typeface.BOLD));
        textPaint.setTextAlign(Paint.Align.CENTER);
        subTextPaint.setTypeface(Typeface.DEFAULT);
        subTextPaint.setTextAlign(Paint.Align.CENTER);
        setClickable(true);
    }

    void bind(PadMap pm, int accentColor, int selectedDsBtn, Listener l) {
        this.padMap = pm;
        this.accent = accentColor;
        this.selectedDs = selectedDsBtn;
        this.listener = l;
        invalidate();
    }

    private int dsIndexForPad(String padId) {
        for (int i = 0; i < padMap.pad.length; i++) {
            if (padId.equals(padMap.pad[i])) return i;
        }
        return -1;
    }

    @Override
    protected void onDraw(Canvas c) {
        super.onDraw(c);
        final float w = getWidth();
        final float h = getHeight();
        if (w <= 0 || h <= 0) return;

        // Fit a 460x280 virtual coordinate space centered in the view
        final float vw = 460f;
        final float vh = 280f;
        final float scale = Math.min(w / vw, h / vh) * 0.94f;
        final float ox = (w - vw * scale) * 0.5f;
        final float oy = (h - vh * scale) * 0.5f;

        bodyStroke.setStrokeWidth(Math.max(2f, 2.2f * scale));
        btnStroke.setStrokeWidth(Math.max(1.5f, 1.8f * scale));
        linePaint.setStrokeWidth(Math.max(1.2f, 1.4f * scale));
        linePaint.setColor(0xFF3B4D6B);

        // Helper mapping virtual -> canvas
        // Controller main silhouette (centered around x=230, y=145)
        final float bx = ox + 230f * scale;
        final float by = oy + 145f * scale;

        // Draw shoulder bumpers behind main body
        drawBumper(c, ox + 128f * scale, oy + 58f * scale, 56f * scale, 20f * scale, scale, 0); // lb
        drawBumper(c, ox + 332f * scale, oy + 58f * scale, 56f * scale, 20f * scale, scale, 1); // rb

        // Gamepad body + grips path in virtual coords
        final Path body = new Path();
        body.moveTo(ox + 102f * scale, oy + 68f * scale);
        body.quadTo(ox + 230f * scale, oy + 60f * scale, ox + 358f * scale, oy + 68f * scale);
        body.quadTo(ox + 402f * scale, oy + 76f * scale, ox + 414f * scale, oy + 148f * scale);
        body.quadTo(ox + 422f * scale, oy + 216f * scale, ox + 382f * scale, oy + 232f * scale);
        body.quadTo(ox + 352f * scale, oy + 240f * scale, ox + 332f * scale, oy + 196f * scale);
        body.quadTo(ox + 314f * scale, oy + 174f * scale, ox + 230f * scale, oy + 174f * scale);
        body.quadTo(ox + 146f * scale, oy + 174f * scale, ox + 128f * scale, oy + 196f * scale);
        body.quadTo(ox + 108f * scale, oy + 240f * scale, ox + 78f * scale, oy + 232f * scale);
        body.quadTo(ox + 38f * scale, oy + 216f * scale, ox + 46f * scale, oy + 148f * scale);
        body.quadTo(ox + 58f * scale, oy + 76f * scale, ox + 102f * scale, oy + 68f * scale);
        body.close();
        c.drawPath(body, bodyPaint);
        c.drawPath(body, bodyStroke);

        // Subtle analog sticks (visual reference, non-bindable)
        drawStick(c, ox + 174f * scale, oy + 146f * scale, 19f * scale);
        drawStick(c, ox + 286f * scale, oy + 146f * scale, 19f * scale);

        // Center Select / Start pills
        drawCenterPill(c, ox + 196f * scale, oy + 104f * scale, 22f * scale, 11f * scale, scale, 2); // back
        drawCenterPill(c, ox + 264f * scale, oy + 104f * scale, 22f * scale, 11f * scale, scale, 3); // start

        // D-Pad (4 directions around 122, 118)
        final float dcx = ox + 122f * scale;
        final float dcy = oy + 118f * scale;
        final float dOff = 22f * scale;
        final float dSz = 16f * scale;
        drawDpadDir(c, dcx, dcy - dOff, dSz, scale, 4); // up
        drawDpadDir(c, dcx, dcy + dOff, dSz, scale, 5); // down
        drawDpadDir(c, dcx - dOff, dcy, dSz, scale, 6); // left
        drawDpadDir(c, dcx + dOff, dcy, dSz, scale, 7); // right
        // D-pad center cap
        btnPaint.setColor(0xFF0E1420);
        c.drawCircle(dcx, dcy, 7f * scale, btnPaint);

        // Face buttons diamond (around 338, 118)
        final float fcx = ox + 338f * scale;
        final float fcy = oy + 118f * scale;
        final float fOff = 23f * scale;
        final float fRad = 13.5f * scale;
        drawFaceBtn(c, fcx, fcy - fOff, fRad, scale, 8);  // north
        drawFaceBtn(c, fcx + fOff, fcy, fRad, scale, 9);  // east
        drawFaceBtn(c, fcx, fcy + fOff, fRad, scale, 10); // south
        drawFaceBtn(c, fcx - fOff, fcy, fRad, scale, 11); // west

        // Callout labels around the controller for quick scanning
        drawCallout(c, 0, ox + 128f * scale, oy + 22f * scale, scale, "L1/LB");
        drawCallout(c, 1, ox + 332f * scale, oy + 22f * scale, scale, "R1/RB");
        drawCallout(c, 2, ox + 196f * scale, oy + 76f * scale, scale, "SEL");
        drawCallout(c, 3, ox + 264f * scale, oy + 76f * scale, scale, "START");

        // Bottom hint
        subTextPaint.setColor(LauncherLook.MUTED);
        subTextPaint.setTextSize(11f * scale);
        final String hint = selectedDs >= 0
                ? "Tap any button on the controller (or press it on your gamepad) to bind DS \"" + PadMap.DS_NAMES[selectedDs] + "\""
                : "Tap any button on the controller or list to swap bindings";
        c.drawText(hint, bx, oy + 266f * scale, subTextPaint);
    }

    private void drawStick(Canvas c, float x, float y, float r) {
        c.drawCircle(x, y, r, stickPaint);
        btnStroke.setColor(0xFF28354D);
        c.drawCircle(x, y, r, btnStroke);
        btnPaint.setColor(0xFF1D273B);
        c.drawCircle(x, y, r * 0.68f, btnPaint);
    }

    private void drawBumper(Canvas c, float x, float y, float bw, float bh, float scale, int idx) {
        final int ds = dsIndexForPad(PAD_IDS[idx]);
        final boolean sel = (ds >= 0 && ds == selectedDs);
        final RectF r = new RectF(x - bw * 0.5f, y - bh * 0.5f, x + bw * 0.5f, y + bh * 0.5f);
        hitRects[idx].set(r.left - 8f * scale, r.top - 10f * scale, r.right + 8f * scale, r.bottom + 8f * scale);
        cx[idx] = x;
        cy[idx] = y;
        btnPaint.setColor(sel ? accent : 0xFF1F2B42);
        btnStroke.setColor(sel ? accent : 0xFF3E5070);
        c.drawRoundRect(r, 7f * scale, 7f * scale, btnPaint);
        c.drawRoundRect(r, 7f * scale, 7f * scale, btnStroke);
        textPaint.setColor(sel ? LauncherLook.INK : LauncherLook.TEXT);
        textPaint.setTextSize(11f * scale);
        c.drawText(ds >= 0 ? DS_SHORT[ds] : "-", x, y + 4f * scale, textPaint);
    }

    private void drawCenterPill(Canvas c, float x, float y, float pw, float ph, float scale, int idx) {
        final int ds = dsIndexForPad(PAD_IDS[idx]);
        final boolean sel = (ds >= 0 && ds == selectedDs);
        final RectF r = new RectF(x - pw * 0.5f, y - ph * 0.5f, x + pw * 0.5f, y + ph * 0.5f);
        hitRects[idx].set(r.left - 8f * scale, r.top - 10f * scale, r.right + 8f * scale, r.bottom + 10f * scale);
        cx[idx] = x;
        cy[idx] = y;
        btnPaint.setColor(sel ? accent : 0xFF233049);
        btnStroke.setColor(sel ? accent : 0xFF475B80);
        c.drawRoundRect(r, ph * 0.5f, ph * 0.5f, btnPaint);
        c.drawRoundRect(r, ph * 0.5f, ph * 0.5f, btnStroke);
        textPaint.setColor(sel ? LauncherLook.INK : LauncherLook.TEXT);
        textPaint.setTextSize(8.5f * scale);
        c.drawText(ds >= 0 ? DS_SHORT[ds] : "-", x, y + 3f * scale, textPaint);
    }

    private void drawDpadDir(Canvas c, float x, float y, float sz, float scale, int idx) {
        final int ds = dsIndexForPad(PAD_IDS[idx]);
        final boolean sel = (ds >= 0 && ds == selectedDs);
        final RectF r = new RectF(x - sz * 0.5f, y - sz * 0.5f, x + sz * 0.5f, y + sz * 0.5f);
        hitRects[idx].set(r.left - 4f * scale, r.top - 4f * scale, r.right + 4f * scale, r.bottom + 4f * scale);
        cx[idx] = x;
        cy[idx] = y;
        btnPaint.setColor(sel ? accent : 0xFF202C42);
        btnStroke.setColor(sel ? accent : 0xFF44587A);
        c.drawRoundRect(r, 4f * scale, 4f * scale, btnPaint);
        c.drawRoundRect(r, 4f * scale, 4f * scale, btnStroke);
        textPaint.setColor(sel ? LauncherLook.INK : LauncherLook.TEXT);
        textPaint.setTextSize(9.5f * scale);
        c.drawText(ds >= 0 ? DS_SHORT[ds] : "-", x, y + 3.5f * scale, textPaint);
    }

    private void drawFaceBtn(Canvas c, float x, float y, float rad, float scale, int idx) {
        final int ds = dsIndexForPad(PAD_IDS[idx]);
        final boolean sel = (ds >= 0 && ds == selectedDs);
        hitRects[idx].set(x - rad - 5f * scale, y - rad - 5f * scale, x + rad + 5f * scale, y + rad + 5f * scale);
        cx[idx] = x;
        cy[idx] = y;
        btnPaint.setColor(sel ? accent : 0xFF212E46);
        btnStroke.setColor(sel ? LauncherLook.TEXT : accent);
        c.drawCircle(x, y, rad, btnPaint);
        c.drawCircle(x, y, rad, btnStroke);
        textPaint.setColor(sel ? LauncherLook.INK : LauncherLook.TEXT);
        textPaint.setTextSize(11.5f * scale);
        c.drawText(ds >= 0 ? DS_SHORT[ds] : "-", x, y + 4f * scale, textPaint);
    }

    private void drawCallout(Canvas c, int idx, float px, float py, float scale, String physName) {
        final int ds = dsIndexForPad(PAD_IDS[idx]);
        final boolean sel = (ds >= 0 && ds == selectedDs);
        c.drawLine(cx[idx], cy[idx] - 10f * scale, px, py + 9f * scale, linePaint);
        final float pw = 66f * scale;
        final float ph = 18f * scale;
        final RectF pill = new RectF(px - pw * 0.5f, py - ph * 0.5f, px + pw * 0.5f, py + ph * 0.5f);
        pillPaint.setColor(sel ? accent : LauncherLook.CARD);
        btnStroke.setColor(sel ? accent : LauncherLook.BORDER);
        c.drawRoundRect(pill, 6f * scale, 6f * scale, pillPaint);
        c.drawRoundRect(pill, 6f * scale, 6f * scale, btnStroke);
        subTextPaint.setColor(sel ? LauncherLook.INK : LauncherLook.MUTED);
        subTextPaint.setTextSize(8.5f * scale);
        final String dsName = ds >= 0 ? PadMap.DS_NAMES[ds] : "-";
        c.drawText(physName + " \u2192 " + dsName, px, py + 3f * scale, subTextPaint);
    }

    @Override
    public boolean onTouchEvent(MotionEvent ev) {
        if (ev.getAction() == MotionEvent.ACTION_UP && listener != null) {
            final float x = ev.getX();
            final float y = ev.getY();
            for (int i = 0; i < hitRects.length; i++) {
                if (hitRects[i].contains(x, y)) {
                    listener.onPadButtonTapped(PAD_IDS[i]);
                    return true;
                }
            }
        }
        return super.onTouchEvent(ev);
    }
}
