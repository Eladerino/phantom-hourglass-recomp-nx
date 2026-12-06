package com.ntrrecomp.engine;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * The start screen's look, shared by the DS ports: the same style as the KH Birth by Sleep port's launcher. The
 * game's picture fills the screen behind a left-to-right dark shade; the menu is a column on the left (title, two wide
 * buttons, one row of small ones, a settings line). The picture: one the player picked (Settings > Choose background
 * image, kept as files/launcher_bg.img), else the screenshot of the last Continue point (files/states/resume.png, both
 * DS screens), else the plain title card in the app (res/drawable-nodpi/launcher_cover.png, shown as a case on a
 * blurred copy; no game art ships in the app). Gamepad: the D-pad moves the focus, A presses.
 */
final class LauncherLook {
    static final int REQUEST_BACKGROUND = 41;
    private static final String BG_FILE = "launcher_bg.img";
    private static final int MENU_WIDTH_DP = 440;

    private final Activity a;
    private GameConfig cfg;
    final FrameLayout root;

    LauncherLook(Activity a, GameConfig cfg) {
        this.a = a;
        this.cfg = cfg;
        root = new FrameLayout(a);
        root.setBackgroundColor(Color.BLACK);
    }

    void setGameConfig(GameConfig cfg) { this.cfg = cfg; }

    private File filesDir() { return GameRegistry.filesDir(a, cfg); }

    int dp(float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, a.getResources().getDisplayMetrics()));
    }

    /** Full screen: call from onResume and onWindowFocusChanged. */
    @SuppressWarnings("deprecation")
    void hideSystemBars() {
        if (android.os.Build.VERSION.SDK_INT < 30) {
            a.getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
            return;
        }
        WindowInsetsController c = a.getWindow().getInsetsController();
        if (c != null) {
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    /** Gamepad A presses the focused button; returns true when it handled the key (call from dispatchKeyEvent). */
    boolean onKey(KeyEvent e) {
        if (e.getKeyCode() != KeyEvent.KEYCODE_BUTTON_A) return false;
        View f = a.getCurrentFocus();
        if (f != null && e.getAction() == KeyEvent.ACTION_UP) f.performClick();
        return true;
    }

    // ---- the screen ----

    private boolean portrait() {
        android.util.DisplayMetrics m = a.getResources().getDisplayMetrics();
        return m.heightPixels > m.widthPixels;
    }

    private boolean compact() {
        android.util.DisplayMetrics m = a.getResources().getDisplayMetrics();
        return !portrait() || (m.heightPixels / m.density) < 560f;
    }

    /** Clears the screen and draws the background; returns the menu column to fill. */
    LinearLayout begin(String title, String subtitle, Drawable fallbackArt) {
        root.removeAllViews();
        Bitmap pic = background();
        if (pic != null && isCover(pic)) addCover(pic);
        else if (pic != null) addPicture(pic, !hasCustomBackground());
        else if (fallbackArt != null) {
            View art = new View(a);
            art.setBackground(fallbackArt);
            root.addView(art, new FrameLayout.LayoutParams(-1, -1));
        }
        // Sideways: shade from the left, menu column on the left. Upright: shade from the bottom, menu at the bottom.
        final boolean upright = portrait();
        final boolean tight = compact();
        View scrim = new View(a);
        scrim.setBackground(new GradientDrawable(upright ? GradientDrawable.Orientation.BOTTOM_TOP
                : GradientDrawable.Orientation.LEFT_RIGHT, new int[]{0xF0000000, 0xB0000000, 0x30000000}));
        root.addView(scrim, new FrameLayout.LayoutParams(-1, -1));

        LinearLayout column = new LinearLayout(a);
        column.setOrientation(LinearLayout.VERTICAL);
        column.setGravity(upright ? Gravity.BOTTOM : Gravity.CENTER_VERTICAL);
        if (upright) column.setPadding(dp(20), dp(16), dp(20), dp(24));
        else column.setPadding(dp(32), dp(10), dp(16), dp(10));
        ScrollView scroll = new ScrollView(a);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(column);
        android.util.DisplayMetrics dm = a.getResources().getDisplayMetrics();
        int width = upright ? -1 : Math.min(dp(520), Math.round(dm.widthPixels * 0.64f));
        root.addView(scroll, new FrameLayout.LayoutParams(width, -1, Gravity.START));

        // The version, bottom right on every start screen ("v0.2.0 (4527a78)").
        TextView version = text("v" + cfg.versionName + " (" + cfg.commit + ")", 11, 0x99FFFFFF, false);
        FrameLayout.LayoutParams vlp = new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.END);
        vlp.setMargins(0, 0, dp(16), dp(10));
        root.addView(version, vlp);

        TextView head = text(title, tight ? 20f : 26f, Color.WHITE, true);
        head.setLineSpacing(0f, 0.92f);
        column.addView(head);
        TextView sub = text(subtitle, tight ? 12f : 14f, 0xFFB8C7E0, false);
        sub.setPadding(0, dp(2), 0, dp(tight ? 6 : 12));
        column.addView(sub);
        return column;
    }

    TextView text(String s, float sp, int color, boolean bold) {
        TextView t = new TextView(a);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        return t;
    }

    /** A small grey line (the settings summary, a hint). */
    TextView note(LinearLayout column, String s) {
        TextView t = text(s, 12, 0xFF9FB0CC, false);
        column.addView(t);
        return t;
    }

    /** A full-width rounded button with a bold label and an optional detail line. */
    View button(LinearLayout parent, String label, String detail, Runnable click) {
        final boolean tight = compact();
        LinearLayout b = new LinearLayout(a);
        b.setOrientation(LinearLayout.VERTICAL);
        b.setPadding(dp(tight ? 14 : 18), dp(tight ? 6 : 9), dp(tight ? 14 : 18), dp(tight ? 6 : 9));
        b.addView(text(label, tight ? 16f : 18f, Color.WHITE, true));
        if (detail != null) {
            TextView d = text(detail, tight ? 11.5f : 12.5f, 0xFFC8D2E6, false);
            d.setMaxLines(2);
            b.addView(d);
        }
        b.setBackground(states());
        b.setFocusable(true);
        b.setClickable(true);
        b.setOnClickListener(v -> click.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(tight ? 5 : 7);
        parent.addView(b, lp);
        return b;
    }

    /** A row for the small buttons, so the less used actions share one line. */
    LinearLayout row(LinearLayout column) {
        LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        column.addView(row, new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));
        return row;
    }

    View small(LinearLayout row, String label, Runnable click) {
        final boolean tight = compact();
        TextView t = text(label, tight ? 13f : 14f, Color.WHITE, true);
        t.setSingleLine(true);
        t.setEllipsize(android.text.TextUtils.TruncateAt.END);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(6), dp(tight ? 7 : 9), dp(6), dp(tight ? 7 : 9));
        t.setBackground(states());
        t.setFocusable(true);
        t.setClickable(true);
        t.setOnClickListener(v -> click.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        lp.bottomMargin = dp(tight ? 5 : 7);
        if (row.getChildCount() > 0) lp.leftMargin = dp(6);
        row.addView(t, lp);
        return t;
    }

    View tab(LinearLayout row, String label, boolean selected, Runnable click) {
        TextView t = text(label, 13f, Color.WHITE, true);
        t.setSingleLine(true);
        t.setEllipsize(android.text.TextUtils.TruncateAt.END);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(8), dp(6), dp(8), dp(6));
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_pressed}, rounded(0xCC3D6FD6, 0xFFFFFFFF));
        bg.addState(new int[]{android.R.attr.state_focused}, rounded(0xB0284C9C, 0xFFFFFFFF));
        bg.addState(new int[]{}, rounded(selected ? 0xCC284C9C : 0x70101828, selected ? 0xFFFFFFFF : 0x50FFFFFF));
        t.setBackground(bg);
        t.setFocusable(true);
        t.setClickable(true);
        t.setOnClickListener(v -> click.run());
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        lp.bottomMargin = dp(6);
        if (row.getChildCount() > 0) lp.leftMargin = dp(6);
        row.addView(t, lp);
        return t;
    }

    AlertDialog.Builder dialog() {
        return new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert);
    }

    private StateListDrawable states() {
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_pressed}, rounded(0xCC3D6FD6, 0xFFFFFFFF));
        bg.addState(new int[]{android.R.attr.state_focused}, rounded(0xB0284C9C, 0xFFFFFFFF));
        bg.addState(new int[]{}, rounded(0x80101828, 0x60FFFFFF));
        return bg;
    }

    private GradientDrawable rounded(int fill, int stroke) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(dp(14));
        d.setStroke(dp(1), stroke);
        return d;
    }

    // ---- settings (the ones every DS port reads at start; the in-game menu has the rest) ----

    private static final String[] USA_LANG_VALUES = {"auto", "en", "fr", "es"};
    private static final String[] USA_LANG_LABELS = {"Auto (system)", "English", "Fran\u00e7ais", "Espa\u00f1ol"};
    private static final String[] EUR_LANG_VALUES = {"auto", "en", "fr", "de", "it", "es"};
    private static final String[] EUR_LANG_LABELS = {"Auto (system)", "English", "Fran\u00e7ais", "Deutsch", "Italiano", "Espa\u00f1ol"};

    /** True when the installed ROM's header carries the European game code (e.g. AZEP or BKIP). */
    static boolean isEuropeRom(File filesDir, String romRelPath, String europeGameCode) {
        if (europeGameCode == null || europeGameCode.length() != 4) return false;
        final File f = new File(filesDir, romRelPath);
        if (!f.isFile() || f.length() < 16) return false;
        try (java.io.FileInputStream in = new java.io.FileInputStream(f)) {
            final byte[] hdr = new byte[16];
            if (in.read(hdr) == 16) {
                return hdr[12] == europeGameCode.charAt(0) && hdr[13] == europeGameCode.charAt(1)
                        && hdr[14] == europeGameCode.charAt(2) && hdr[15] == europeGameCode.charAt(3);
            }
        } catch (java.io.IOException ignored) {
        }
        return false;
    }

    private static int langIndex(String[] values, String code) {
        for (int i = 0; i < values.length; i++) if (values[i].equals(code)) return i;
        return 0;
    }

    /** "GPU \u00b7 2\u00d7 \u00b7 smooth" from the game's settings. */
    static String summary(SharedPreferences p, boolean gpuDefault) {
        boolean gpu = p.getBoolean("gpu", gpuDefault);
        StringBuilder b = new StringBuilder(gpu ? "GPU" : "Software");
        if (gpu) b.append(" \u00b7 ").append(Math.max(1, Math.min(4, p.getInt("scale", 2)))).append("\u00d7");
        if (p.getBoolean("smooth", false)) b.append(" \u00b7 smooth");
        if (p.getBoolean("hd_text", false)) b.append(" \u00b7 HD text");
        if (p.getBoolean("stretch", false)) b.append(" \u00b7 stretched");
        b.append(p.getBoolean("portrait", false) ? " \u00b7 upright" : " \u00b7 sideways");
        String lang = p.getString("language", "auto");
        if (!"auto".equals(lang)) b.append(" \u00b7 ").append(lang.toUpperCase(java.util.Locale.US));
        return b.toString();
    }

    private static final String[] DS_BTN_NAMES = {
            "DS A", "DS B", "DS X", "DS Y", "DS L", "DS R",
            "DS Start", "DS Select", "DS Up", "DS Down", "DS Left", "DS Right"
    };
    private static final String[] PAD_IDS = {
            "south", "east", "west", "north", "lb", "rb",
            "start", "back", "up", "down", "left", "right"
    };
    private static final String[] PAD_LABELS = {
            "Bottom (A on Xbox / B on Nintendo)", "Right (B on Xbox / A on Nintendo)",
            "Left (X on Xbox / Y on Nintendo)", "Top (Y on Xbox / X on Nintendo)",
            "LB / L1", "RB / R1",
            "Start / Menu", "Select / Back",
            "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right"
    };
    private static final String[] PAD_XBOX = {
            "south", "east", "west", "north", "lb", "rb", "start", "back", "up", "down", "left", "right"
    };
    private static final String[] PAD_NINTENDO = {
            "east", "south", "north", "west", "lb", "rb", "start", "back", "up", "down", "left", "right"
    };

    private static int padIndexOf(String id) {
        for (int i = 0; i < PAD_IDS.length; i++) if (PAD_IDS[i].equals(id)) return i;
        return -1;
    }

    private String[] loadPadMap() {
        final String[] map = Arrays.copyOf(PAD_XBOX, PAD_XBOX.length);
        final File ini = new File(filesDir(), "settings.ini");
        if (!ini.isFile()) return map;
        try (BufferedReader r = new BufferedReader(new FileReader(ini))) {
            String line;
            while ((line = r.readLine()) != null) {
                if (!line.startsWith("pad_map=")) continue;
                final String[] parts = line.substring(8).trim().split(",");
                for (int i = 0; i < Math.min(parts.length, map.length); i++) {
                    if (padIndexOf(parts[i].trim()) >= 0) map[i] = parts[i].trim();
                }
                break;
            }
        } catch (IOException ignored) {}
        return map;
    }

    private void savePadMap(String[] map) {
        final File ini = new File(filesDir(), "settings.ini");
        final File parent = ini.getParentFile();
        if (parent != null) parent.mkdirs();
        final List<String> lines = new ArrayList<>();
        boolean wrote = false;
        final StringBuilder sb = new StringBuilder("pad_map=");
        for (int i = 0; i < map.length; i++) {
            if (i > 0) sb.append(',');
            sb.append(map[i]);
        }
        final String padLine = sb.toString();
        if (ini.isFile()) {
            try (BufferedReader r = new BufferedReader(new FileReader(ini))) {
                String line;
                while ((line = r.readLine()) != null) {
                    if (line.startsWith("pad_map=")) {
                        lines.add(padLine);
                        wrote = true;
                    } else {
                        lines.add(line);
                    }
                }
            } catch (IOException ignored) {}
        }
        if (!wrote) lines.add(padLine);
        try (FileOutputStream out = new FileOutputStream(ini)) {
            for (String l : lines) {
                out.write((l + "\n").getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException ignored) {}
    }

    private final class ControllerDiagramView extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        String activePad = "south";

        ControllerDiagramView() { super(a); }

        @Override protected void onMeasure(int wSpec, int hSpec) {
            setMeasuredDimension(MeasureSpec.getSize(wSpec), dp(156));
        }

        private void drawPart(Canvas c, float cx, float cy, float s, float rx, float ry, float rw, float rh,
                              float rad, String id) {
            final boolean hi = id.equals(activePad);
            final RectF r = new RectF(cx + rx * s, cy + ry * s, cx + (rx + rw) * s, cy + (ry + rh) * s);
            paint.setColor(hi ? cfg.accentColor : 0xFF263144);
            c.drawRoundRect(r, rad * s, rad * s, paint);
        }

        @Override protected void onDraw(Canvas c) {
            final float w = getWidth(), h = getHeight();
            final float cx = w * 0.5f, cy = h * 0.52f;
            final float s = Math.min(w / 320f, h / 210f);

            // Shoulder bumpers
            drawPart(c, cx, cy, s, -116, -92, 64, 18, 7, "lb");
            drawPart(c, cx, cy, s, 52, -92, 64, 18, 7, "rb");

            // Body + grips
            paint.setColor(0xFF374151);
            c.drawRoundRect(new RectF(cx - 122 * s, cy - 76 * s, cx + 122 * s, cy + 38 * s), 42 * s, 42 * s, paint);
            c.drawRoundRect(new RectF(cx - 128 * s, cy - 28 * s, cx - 60 * s, cy + 98 * s), 30 * s, 30 * s, paint);
            c.drawRoundRect(new RectF(cx + 60 * s, cy - 28 * s, cx + 128 * s, cy + 98 * s), 30 * s, 30 * s, paint);

            paint.setColor(0xFF161E2E);
            c.drawRoundRect(new RectF(cx - 120 * s, cy - 74 * s, cx + 120 * s, cy + 36 * s), 40 * s, 40 * s, paint);
            c.drawRoundRect(new RectF(cx - 126 * s, cy - 26 * s, cx - 62 * s, cy + 96 * s), 28 * s, 28 * s, paint);
            c.drawRoundRect(new RectF(cx + 62 * s, cy - 26 * s, cx + 126 * s, cy + 96 * s), 28 * s, 28 * s, paint);

            // Touchpad accent
            paint.setColor(0xFF1E293B);
            c.drawRoundRect(new RectF(cx - 42 * s, cy - 66 * s, cx + 42 * s, cy - 26 * s), 8 * s, 8 * s, paint);

            // Select / Start
            drawPart(c, cx, cy, s, -64, -56, 14, 20, 6, "back");
            drawPart(c, cx, cy, s, 50, -56, 14, 20, 6, "start");

            // D-pad
            paint.setColor(0xFF263144);
            c.drawRoundRect(new RectF(cx - 88 * s, cy - 34 * s, cx - 68 * s, cy - 14 * s), 4 * s, 4 * s, paint);
            drawPart(c, cx, cy, s, -87, -52, 18, 20, 4, "up");
            drawPart(c, cx, cy, s, -87, -16, 18, 20, 4, "down");
            drawPart(c, cx, cy, s, -106, -33, 20, 18, 4, "left");
            drawPart(c, cx, cy, s, -70, -33, 20, 18, 4, "right");

            // Face buttons
            drawPart(c, cx, cy, s, 68, -54, 20, 20, 10, "north");
            drawPart(c, cx, cy, s, 48, -34, 20, 20, 10, "west");
            drawPart(c, cx, cy, s, 88, -34, 20, 20, 10, "east");
            drawPart(c, cx, cy, s, 68, -14, 20, 20, 10, "south");

            // Thumbsticks
            for (float sx : new float[]{-38f, 38f}) {
                paint.setColor(0xFF0F1520);
                c.drawCircle(cx + sx * s, cy + 22 * s, 20 * s, paint);
                paint.setColor(0xFF2B3548);
                c.drawCircle(cx + sx * s, cy + 22 * s, 16 * s, paint);
                paint.setColor(0xFF1B2333);
                c.drawCircle(cx + sx * s, cy + 22 * s, 11 * s, paint);
            }
        }
    }

    /** Visual controller layout viewer and customizer (writes pad_map in settings.ini). */
    void controls(Runnable back) {
        final String[] map = loadPadMap();
        final ScrollView scroll = new ScrollView(a);
        final LinearLayout root = new LinearLayout(a);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(16), dp(8), dp(16), dp(8));

        final ControllerDiagramView diagram = new ControllerDiagramView();
        diagram.activePad = map[0];
        root.addView(diagram);

        final TextView[] rowLabels = new TextView[DS_BTN_NAMES.length];
        final Runnable refresh = () -> {
            for (int i = 0; i < DS_BTN_NAMES.length; i++) {
                final int pIdx = padIndexOf(map[i]);
                final String lbl = pIdx >= 0 ? PAD_LABELS[pIdx] : map[i];
                rowLabels[i].setText(DS_BTN_NAMES[i] + "  \u2192  " + lbl);
            }
        };

        final LinearLayout presets = new LinearLayout(a);
        presets.setOrientation(LinearLayout.HORIZONTAL);
        presets.setPadding(0, dp(8), 0, dp(10));
        final String[] pNames = {"Xbox", "Nintendo", "Reset"};
        for (int p = 0; p < 3; p++) {
            final int preset = p;
            final TextView btn = new TextView(a);
            btn.setText(pNames[p]);
            btn.setTextColor(Color.WHITE);
            btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            btn.setPadding(dp(14), dp(8), dp(14), dp(8));
            btn.setBackground(states());
            btn.setFocusable(true);
            btn.setOnClickListener(v -> {
                final String[] src = preset == 1 ? PAD_NINTENDO : PAD_XBOX;
                System.arraycopy(src, 0, map, 0, map.length);
                savePadMap(map);
                diagram.activePad = map[0];
                diagram.invalidate();
                refresh.run();
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.rightMargin = dp(8);
            presets.addView(btn, lp);
        }
        root.addView(presets);

        for (int i = 0; i < DS_BTN_NAMES.length; i++) {
            final int dsIdx = i;
            final TextView row = new TextView(a);
            row.setTextColor(0xFFE5E7EB);
            row.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            row.setPadding(dp(12), dp(10), dp(12), dp(10));
            row.setBackground(states());
            row.setFocusable(true);
            row.setOnFocusChangeListener((v, has) -> {
                if (has) {
                    diagram.activePad = map[dsIdx];
                    diagram.invalidate();
                }
            });
            row.setOnClickListener(v -> {
                diagram.activePad = map[dsIdx];
                diagram.invalidate();
                final int cur = Math.max(0, padIndexOf(map[dsIdx]));
                dialog().setTitle("Bind " + DS_BTN_NAMES[dsIdx])
                        .setSingleChoiceItems(PAD_LABELS, cur, (d, which) -> {
                            d.dismiss();
                            final String chosen = PAD_IDS[which];
                            for (int j = 0; j < map.length; j++) {
                                if (j != dsIdx && map[j].equals(chosen)) map[j] = map[dsIdx];
                            }
                            map[dsIdx] = chosen;
                            savePadMap(map);
                            diagram.activePad = chosen;
                            diagram.invalidate();
                            refresh.run();
                        })
                        .setNegativeButton("Cancel", null)
                        .show();
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.bottomMargin = dp(6);
            rowLabels[i] = row;
            root.addView(row, lp);
        }
        refresh.run();

        final TextView legend = new TextView(a);
        legend.setText("Left Stick: Move \u00b7 L3: Swap Screen  |  Right Stick: Stylus \u00b7 R3: Blow  |  Select+Start: Menu");
        legend.setTextColor(0xFF9CA3AF);
        legend.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        legend.setPadding(0, dp(6), 0, dp(4));
        root.addView(legend);

        scroll.addView(root);
        dialog().setTitle("Controls")
                .setView(scroll)
                .setPositiveButton("Done", (x, w) -> back.run())
                .setOnCancelListener(x -> back.run())
                .show();
    }

    /** Developer options (testing only): Performance log and Dev menu. */
    void developer(SharedPreferences p, Runnable back) {
        final String[] items = {
                "Performance log (frame timing in the log, for slowdown reports)",
                "Dev menu (test state library and warp menu)",
        };
        final boolean[] on = {
                p.getBoolean("perf_log", false),
                p.getBoolean("dev", false),
        };
        dialog().setTitle("Developer (testing only)")
                .setMultiChoiceItems(items, on, (x, which, checked) -> {
                    final String key = which == 0 ? "perf_log" : "dev";
                    p.edit().putBoolean(key, checked).apply();
                })
                .setPositiveButton("Done", (x, w) -> back.run())
                .setOnCancelListener(x -> back.run()).show();
    }

    void settings(SharedPreferences p, boolean gpuDefault, Runnable changed) {
        final boolean gpu = p.getBoolean("gpu", gpuDefault);
        final int scale = Math.max(1, Math.min(4, p.getInt("scale", 2)));
        final boolean eur = isEuropeRom(filesDir(), cfg.romRelPath, cfg.europeGameCode);
        final String[] langValues = eur ? EUR_LANG_VALUES : USA_LANG_VALUES;
        final String[] langLabels = eur ? EUR_LANG_LABELS : USA_LANG_LABELS;
        final int lang = langIndex(langValues, p.getString("language", "auto"));
        String[] items = {
                "Renderer: " + (gpu ? "GPU" : "Software"),
                "Resolution: " + scale + "\u00d7" + (gpu ? "" : " (GPU only)"),
                "Language: " + langLabels[lang],
                (p.getBoolean("smooth", false) ? "\u2713 " : "   ") + "Smooth picture",
                (p.getBoolean("hd_text", false) ? "\u2713 " : "   ") + "HD dialogue text",
                (p.getBoolean("stretch", false) ? "\u2713 " : "   ") + "Stretch to fill the screen",
                (p.getBoolean("portrait", false) ? "\u2713 " : "   ") + "Hold the phone upright (both screens stacked)",
                UpdateCheck.supported(cfg) ? (UpdateCheck.enabled(cfg, p) ? "\u2713 " : "   ") + "Check GitHub for app updates"
                        : "   App updates: not for this build (made on a PC)",
                "Choose background image\u2026",
                hasCustomBackground() ? "Use the game's cover again" : null,
        };
        int n = items[9] == null ? 9 : 10;
        String[] shown = java.util.Arrays.copyOf(items, n);
        // Dual-screen handhelds (DualDisplay): only with a second display.
        final String secondFound = DualDisplay.found(a);
        final int dualItem = secondFound != null ? shown.length : -1;
        if (secondFound != null) {
            shown = java.util.Arrays.copyOf(shown, shown.length + 1);
            shown[dualItem] = "Dual screen: " + (!DualDisplay.enabled(p) ? "off"
                    : DualDisplay.shows(p) == DualDisplay.SHOWS_TOP ? "top screen on the second display"
                    : "touch screen on the second display");
        }
        // Controls + Developer options, last (for controller layout & bug reports).
        final int controlsItem = shown.length;
        final int devItem = shown.length + 1;
        shown = java.util.Arrays.copyOf(shown, shown.length + 2);
        shown[controlsItem] = "Controls\u2026";
        shown[devItem] = "Developer options\u2026";
        dialog().setTitle("Settings").setItems(shown, (d, w) -> {
            if (w == controlsItem) {
                controls(() -> settings(p, gpuDefault, changed));
                return;
            }
            if (w == devItem) {
                developer(p, () -> settings(p, gpuDefault, changed));
                return;
            }
            if (w == dualItem) {
                final String[] choices = {"Off (one screen)", "Touch screen on the second display (AYN Thor)",
                        "Top screen on the second display"};
                final int current = !DualDisplay.enabled(p) ? 0 : DualDisplay.shows(p) == DualDisplay.SHOWS_TOP ? 2 : 1;
                dialog().setTitle("Dual screen (" + secondFound + ")").setSingleChoiceItems(choices, current, (x, which) -> {
                    x.dismiss();
                    final SharedPreferences.Editor e = p.edit().putBoolean(DualDisplay.PREF_ON, which != 0);
                    if (which != 0) e.putInt(DualDisplay.PREF_SHOWS, which == 2 ? DualDisplay.SHOWS_TOP : DualDisplay.SHOWS_TOUCH);
                    e.apply();
                    changed.run();
                    settings(p, gpuDefault, changed);
                }).setNegativeButton("Back", null).show();
                return;
            }
            switch (w) {
                case 0: p.edit().putBoolean("gpu", !gpu).apply(); break;
                case 1: {
                    String[] choices = {"1\u00d7 (DS original)", "2\u00d7", "3\u00d7", "4\u00d7"};
                    dialog().setTitle("Resolution").setSingleChoiceItems(choices, scale - 1, (x, which) -> {
                        x.dismiss();
                        p.edit().putInt("scale", which + 1).apply();
                        changed.run();
                        settings(p, gpuDefault, changed);
                    }).setNegativeButton("Back", null).show();
                    return;
                }
                case 2: {
                    dialog().setTitle("Language").setSingleChoiceItems(langLabels, lang, (x, which) -> {
                        x.dismiss();
                        p.edit().putString("language", langValues[which]).apply();
                        changed.run();
                        settings(p, gpuDefault, changed);
                    }).setNegativeButton("Back", null).show();
                    return;
                }
                case 3: p.edit().putBoolean("smooth", !p.getBoolean("smooth", false)).apply(); break;
                case 4: p.edit().putBoolean("hd_text", !p.getBoolean("hd_text", false)).apply(); break;
                case 5: p.edit().putBoolean("stretch", !p.getBoolean("stretch", false)).apply(); break;
                case 6: p.edit().putBoolean("portrait", !p.getBoolean("portrait", false)).apply(); break;
                case 7:
                    if (!UpdateCheck.supported(cfg)) return;
                    p.edit().putBoolean(UpdateCheck.PREF_ON, !UpdateCheck.enabled(cfg, p)).apply();
                    break;
                case 8: pickBackground(); return;
                case 9: clearBackground(); changed.run(); return;
                default: return;
            }
            changed.run();
            settings(p, gpuDefault, changed);
        }).setNegativeButton("Done", null).show();
    }

    // ---- background picture ----

    boolean hasCustomBackground() { return new File(filesDir(), BG_FILE).isFile(); }

    void clearBackground() {
        //noinspection ResultOfMethodCallIgnored
        new File(filesDir(), BG_FILE).delete();
    }

    void pickBackground() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("image/*");
        try {
            a.startActivityForResult(i, REQUEST_BACKGROUND);
        } catch (Exception e) {
            dialog().setMessage("No file picker available").setPositiveButton("OK", null).show();
        }
    }

    /** Copies the picked picture into app storage if it decodes; returns an error message or null. */
    String importBackground(Uri uri) {
        final File dir = filesDir();
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        File tmp = new File(dir, BG_FILE + ".tmp");
        try (InputStream in = a.getContentResolver().openInputStream(uri); OutputStream out = new FileOutputStream(tmp)) {
            if (in == null) throw new IOException("can't open the file");
            byte[] buf = new byte[1 << 16];
            long total = 0;
            for (int n; (n = in.read(buf)) > 0; ) {
                out.write(buf, 0, n);
                if ((total += n) > 40L << 20) throw new IOException("the picture is too big (over 40 MB)");
            }
        } catch (IOException e) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return "Could not use that picture: " + e.getMessage();
        }
        if (decode(tmp) == null) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return "That file isn't a picture this phone can read.";
        }
        //noinspection ResultOfMethodCallIgnored
        tmp.renameTo(new File(filesDir(), BG_FILE));
        return null;
    }

    private Bitmap decode(File f) {
        if (!f.isFile()) return null;
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(f.getAbsolutePath(), o);
        if (o.outWidth <= 0 || o.outHeight <= 0) return null;
        int max = Math.max(a.getResources().getDisplayMetrics().widthPixels, a.getResources().getDisplayMetrics().heightPixels);
        int sample = 1;
        while (Math.max(o.outWidth, o.outHeight) / (sample * 2) >= max) sample *= 2;
        o = new BitmapFactory.Options();
        o.inSampleSize = sample;
        return BitmapFactory.decodeFile(f.getAbsolutePath(), o);
    }

    /** Picked picture, else the Continue screenshot, else the title card in the app (res/drawable-nodpi/launcher_cover). */
    private Bitmap background() {
        final File dir = filesDir();
        Bitmap b = decode(new File(dir, BG_FILE));
        if (b != null) return b;
        if ((b = decode(new File(dir, "states/resume.png"))) != null) return b;
        int id = a.getResources().getIdentifier("launcher_cover", "drawable", a.getPackageName());
        return id != 0 ? BitmapFactory.decodeResource(a.getResources(), id) : null;
    }

    private boolean isCover(Bitmap pic) {
        if (hasCustomBackground()) return pic.getWidth() < pic.getHeight() * 1.2f;
        return !new File(filesDir(), "states/resume.png").isFile()
                && a.getResources().getIdentifier("launcher_cover", "drawable", a.getPackageName()) != 0;
    }

    /**
     * Box art: a blurred, enlarged copy fills the screen and the cover stands as a case with rounded corners and a
     * shadow in the free area (right of the menu sideways, above it upright).
     */
    private void addCover(final Bitmap pic) {
        ImageView back = new ImageView(a);
        if (android.os.Build.VERSION.SDK_INT >= 31) {
            back.setImageBitmap(Bitmap.createScaledBitmap(pic, 256, Math.max(1, 256 * pic.getHeight() / pic.getWidth()), true));
            back.setRenderEffect(android.graphics.RenderEffect.createBlurEffect(dp(18), dp(18),
                    android.graphics.Shader.TileMode.CLAMP));
        } else {
            Bitmap b = Bitmap.createScaledBitmap(pic, 40, Math.max(1, 40 * pic.getHeight() / pic.getWidth()), true);
            for (int i = 0; i < 4; i++) b = Bitmap.createScaledBitmap(b, b.getWidth() * 2, b.getHeight() * 2, true);
            back.setImageBitmap(b);
        }
        back.setScaleType(ImageView.ScaleType.CENTER_CROP);
        root.addView(back, new FrameLayout.LayoutParams(-1, -1));

        final boolean upright = portrait();
        final int menuWidth = dp(MENU_WIDTH_DP);
        final ImageView card = new ImageView(a);
        card.setImageBitmap(pic);
        card.setScaleType(ImageView.ScaleType.FIT_XY);
        GradientDrawable shape = new GradientDrawable();
        shape.setCornerRadius(dp(10));
        shape.setColor(Color.BLACK);
        card.setBackground(shape);
        card.setClipToOutline(true);
        card.setElevation(dp(24));
        root.addView(card, new FrameLayout.LayoutParams(0, 0));
        root.addOnLayoutChangeListener((v, l, t, r, b, ol, ot, or, ob) -> {
            int w = r - l, h = b - t;
            if (w == 0) return;
            // The free area: right of the menu (sideways) or the top 45% of the screen (upright).
            float fx = upright ? 0 : menuWidth, fw = upright ? w : Math.max(1, w - menuWidth);
            float fh = upright ? h * 0.45f : h;
            int ch = Math.round(Math.min(fh * (upright ? 0.8f : 0.74f), fw * 0.8f * pic.getHeight() / pic.getWidth()));
            int cw = ch * pic.getWidth() / pic.getHeight();
            FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) card.getLayoutParams();
            int left = Math.round(fx + (fw - cw) / 2f), top = Math.round((fh - ch) / 2f);
            if (lp.width == cw && lp.height == ch && lp.leftMargin == left && lp.topMargin == top) return;
            lp.width = cw; lp.height = ch; lp.leftMargin = left; lp.topMargin = top;
            card.post(() -> card.setLayoutParams(lp));
        });
    }

    /**
     * Places the picture in the area right of the menu, centred. A picked picture covers that area; the DS
     * screenshot (two screens, taller than wide) is shown whole at full height, with soft dark edges.
     */
    private void addPicture(final Bitmap pic, final boolean screenshot) {
        final int menuWidth = portrait() ? 0 : dp(MENU_WIDTH_DP);
        final View left = new View(a), right = new View(a);
        left.setBackground(new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[]{0xFF000000, 0x00000000}));
        right.setBackground(new GradientDrawable(GradientDrawable.Orientation.RIGHT_LEFT, new int[]{0xFF000000, 0x00000000}));
        ImageView bg = new ImageView(a) {
            @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
                super.onLayout(changed, l, t, r, b);
                final int w = r - l, h = b - t;
                float free = Math.max(1, w - menuWidth);
                float scale = screenshot ? h / (float) pic.getHeight()
                        : Math.max(free / pic.getWidth(), h / (float) pic.getHeight());
                float targetX = menuWidth + free / 2f;
                Matrix m = new Matrix();
                m.setScale(scale, scale);
                final float x0 = targetX - pic.getWidth() * scale / 2f;
                m.postTranslate(x0, (h - pic.getHeight() * scale) / 2f);
                setImageMatrix(m);
                final int edgeL = Math.round(x0), edgeR = Math.round(x0 + pic.getWidth() * scale);
                post(() -> {
                    place(left, edgeL > 0 ? edgeL : 0, edgeL > 0 ? dp(64) : 0);
                    place(right, edgeR - dp(64), edgeR < w ? dp(64) : 0);
                });
            }
        };
        bg.setImageBitmap(pic);
        bg.setScaleType(ImageView.ScaleType.MATRIX);
        root.addView(bg, new FrameLayout.LayoutParams(-1, -1));
        root.addView(left, new FrameLayout.LayoutParams(0, -1, Gravity.START));
        root.addView(right, new FrameLayout.LayoutParams(0, -1, Gravity.START));
    }

    private static void place(View v, int left, int width) {
        FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) v.getLayoutParams();
        if (lp.leftMargin == left && lp.width == width) return;
        lp.leftMargin = left;
        lp.width = width;
        v.setLayoutParams(lp);
    }
}
