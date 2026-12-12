package com.ntrrecomp.engine;

import android.app.AlertDialog;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextUtils;
import android.text.style.ForegroundColorSpan;
import android.text.style.StyleSpan;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.function.IntConsumer;

/**
 * The game's menu (the pad's ≡ button, or Select + Start): a panel over the right part of the screen, the game still
 * visible beside it. The same tabs, sections, rows, words and colours as the PC menu (engine/frontend/src/menu*.cpp);
 * the rows come from MenuRows, which MenuRowsTest checks against the PC's. Tapping outside it, ✕ or Back closes it.
 *
 * A controller: Up / Down move between the rows, Left / Right change a row's value, A chooses, B goes back (a page,
 * then the menu), L / R change tabs, Start closes; on STATES X saves and Y loads.
 */
final class GameMenu {
    // The PC menu's colours (engine/frontend/src/menu_detail.hpp).
    private static final int SCRIM = 0x61000000, PANEL = 0xF6121A22, ROWS_BG = 0xFF0B1219, SELECTION = 0xFF1E3446,
            TAB_BG = 0xFF1B2836, CHIP = 0xFF070D13, EDGE = 0xFF2E4356, TEXT = 0xFFEDF2F5, MUTED = 0xFFA9B8C4,
            HELP_TEXT = 0xFFC7D3DD, BRASS = 0xFFE8B84B, INK = 0xFF161106, SEA = 0xFF5BC8D6, SIGNAL = 0xFF8FD07A,
            ON_GREEN = 0xFF6FCE6B, OFF = 0xFF9AA9B5, DISABLED = 0xFF8A9AA8, DANGER = 0xFFFF8A7A, TAB_TEXT = 0xFFB7C5D1;
    private static final int SLOTS = 12, COLUMNS = 3;
    private static final long REPEAT_FIRST_MS = 380, REPEAT_NEXT_MS = 90, TICK_MS = 900;

    private final NtrGameActivity activity;
    private final DsPad pad;
    private final SharedPreferences prefs;
    private final GameConfig cfg;
    private final float dp;
    private final boolean ph, st;  // the game: Phantom Hourglass (a ship) or Spirit Tracks (a train)
    private final int accent;
    private final Handler handler = new Handler(Looper.getMainLooper());

    private FrameLayout root;
    private LinearLayout tabStrip;
    private HorizontalScrollView tabScroll;
    private TextView tabLeft, tabRight, fpsText, footer;
    private ScrollView scroll;
    private LinearLayout list;  // the rows (rebuilt by refresh)
    private ImageView emblem;
    private int panelW;

    private int tab = MenuRows.GAME;
    private String page = MenuRows.MAIN;
    private final List<Item> items = new ArrayList<>();  // the rows shown, top to bottom
    private int focus = -1;
    private String lastSection;

    GameMenu(NtrGameActivity activity, DsPad pad, SharedPreferences prefs, GameConfig cfg) {
        this.activity = activity;
        this.pad = pad;
        this.prefs = prefs;
        this.cfg = cfg;
        this.dp = activity.getResources().getDisplayMetrics().density;
        this.ph = cfg.boatControls;
        this.st = cfg.trainControls;
        this.accent = st ? SIGNAL : SEA;
    }

    private File gameFilesDir() { return GameRegistry.filesDir(activity, cfg); }

    boolean isOpen() { return root != null; }

    private boolean menuPause() { return prefs.getBoolean("menu_pause", true); }  // (Pause in this menu)

    void close() {
        if (root == null) return;
        handler.removeCallbacksAndMessages(null);
        heldDx = heldDy = 0;
        ((ViewGroup) root.getParent()).removeView(root);
        root = null;
        items.clear();
        focus = -1;
        NativeInput.nativeSetMenuHold(false);
    }

    /** Back (B, or the phone's Back): a page goes back to its tab, the tab closes the menu. */
    void back() {
        if (root == null) return;
        if (!page.equals(MenuRows.MAIN)) {
            final String from = page;
            page = MenuRows.MAIN;
            rebuild(from.equals(MenuRows.PAD) ? "controls.pad_page" : "controls.touch_page");
            return;
        }
        close();
    }

    void open() {
        if (root != null) return;
        final ViewGroup host = (ViewGroup) pad.getParent();
        if (host == null) return;
        pad.releaseAll();
        root = new FrameLayout(activity);
        root.setBackgroundColor(SCRIM);
        root.setOnClickListener(v -> close());  // a tap outside the panel

        final int screenW = activity.getResources().getDisplayMetrics().widthPixels;
        final int screenH = activity.getResources().getDisplayMetrics().heightPixels;
        final boolean upright = screenH > screenW;
        // Held sideways: the right 58% (the game beside it); upright: the whole width.
        panelW = upright ? screenW : Math.min(screenW, Math.max(px(380), (int) (screenW * 0.58f)));
        final LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        final GradientDrawable bg = new GradientDrawable();
        bg.setColor(PANEL);
        if (!upright) {
            final float r = px(14);
            bg.setCornerRadii(new float[] {r, r, 0, 0, 0, 0, r, r});
        }
        panel.setBackground(bg);
        panel.setClipToOutline(true);
        panel.setOnClickListener(v -> { });  // taps inside do not close it

        panel.addView(header());
        final View rail = new View(activity);
        rail.setBackgroundColor(accent);
        panel.addView(rail, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(2)));
        panel.addView(tabsRow());
        scroll = new ScrollView(activity);
        scroll.setBackgroundColor(ROWS_BG);
        scroll.setFillViewport(true);
        list = new LinearLayout(activity);
        list.setOrientation(LinearLayout.VERTICAL);
        list.setPadding(0, px(4), 0, px(16));
        scroll.addView(list);
        panel.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1));
        footer = text("", 12, MUTED);
        footer.setPadding(px(14), px(8), px(14), px(10));
        footer.setBackgroundColor(CHIP);
        panel.addView(footer, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        root.addView(panel, new FrameLayout.LayoutParams(panelW, ViewGroup.LayoutParams.MATCH_PARENT, Gravity.END));
        host.addView(root, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
        page = MenuRows.MAIN;
        if (tab == MenuRows.DEV && !dev()) tab = MenuRows.GAME;
        rebuild(null);
        handler.post(tick);
        if (menuPause()) NativeInput.nativeSetMenuHold(true);  // (the game waits behind the menu)
    }

    // ---- the header, the tabs, the footer ---------------------------------------------------------------------------

    private String gameTitle() { return cfg.shortTitle.toUpperCase(Locale.US); }  // (the game's own name, its config)

    private View header() {
        final LinearLayout head = new LinearLayout(activity);
        head.setGravity(Gravity.CENTER_VERTICAL);
        head.setPadding(px(14), px(10), px(6), px(8));
        emblem = new ImageView(activity);
        emblem.setScaleType(ImageView.ScaleType.FIT_CENTER);
        emblemFrame = 0;
        showEmblem();
        head.addView(emblem, new LinearLayout.LayoutParams(px(40), px(40)));
        final SpannableStringBuilder t = new SpannableStringBuilder(gameTitle());
        t.append("  ");
        final int at = t.length();
        t.append("MENU");
        t.setSpan(new ForegroundColorSpan(accent), at, t.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        final TextView title = text("", 16, TEXT);
        title.setText(t);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setLetterSpacing(0.06f);
        title.setSingleLine(true);
        title.setEllipsize(TextUtils.TruncateAt.END);
        title.setPadding(px(10), 0, px(8), 0);
        head.addView(title, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        fpsText = text(fps(), 12, MUTED);
        head.addView(fpsText);
        final TextView x = text("✕", 22, TEXT);
        x.setPadding(px(14), px(4), px(8), px(4));
        x.setContentDescription("Close the menu");
        x.setOnClickListener(v -> close());
        head.addView(x);
        return head;
    }

    private static String fps() { return String.format(Locale.US, "%.1f fps", NativeInput.nativeGameFps()); }

    private View tabsRow() {
        final LinearLayout row = new LinearLayout(activity);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(px(8), px(6), px(8), 0);
        tabLeft = keyBadge("L");
        tabLeft.setOnClickListener(v -> switchTab(-1));
        tabRight = keyBadge("R");
        tabRight.setOnClickListener(v -> switchTab(+1));
        tabScroll = new HorizontalScrollView(activity);
        tabScroll.setHorizontalScrollBarEnabled(false);
        tabStrip = new LinearLayout(activity);
        tabScroll.addView(tabStrip);
        row.addView(tabLeft);
        row.addView(tabScroll, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        row.addView(tabRight);
        return row;
    }

    private TextView keyBadge(String key) {
        final TextView b = text(key, 11, INK);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setGravity(Gravity.CENTER);
        b.setPadding(px(7), px(2), px(7), px(2));
        b.setBackground(rounded(BRASS, 4));
        return b;
    }

    private boolean dev() { return prefs.getBoolean("dev", false) || NativeInput.nativeIsDevEnabled(); }

    private List<Integer> shownTabs() {
        final List<Integer> out = new ArrayList<>();
        for (int t = 0; t < MenuRows.TABS.length; t++)
            if (t != MenuRows.DEV || dev()) out.add(t);
        return out;
    }

    private void buildTabs() {
        tabStrip.removeAllViews();
        for (int t : shownTabs()) {
            final boolean on = t == tab;
            final LinearLayout box = new LinearLayout(activity);
            box.setOrientation(LinearLayout.VERTICAL);
            final TextView name = text(MenuRows.TABS[t], 12, on ? TEXT : TAB_TEXT);
            name.setTypeface(Typeface.DEFAULT_BOLD);
            name.setLetterSpacing(0.06f);
            name.setGravity(Gravity.CENTER);
            name.setPadding(px(12), px(9), px(12), px(8));
            box.addView(name);
            final View under = new View(activity);
            under.setBackgroundColor(on ? accent : 0);
            box.addView(under, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(3)));
            if (on) box.setBackground(roundedTop(TAB_BG, 6));
            box.setContentDescription(MenuRows.TABS[t] + (on ? ", shown" : ""));
            final int which = t;
            box.setOnClickListener(v -> showTab(which));
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.setMargins(px(2), 0, px(2), 0);
            tabStrip.addView(box, lp);
            if (on) tabScroll.post(() -> {
                final int left = box.getLeft(), right = box.getRight(), x = tabScroll.getScrollX(),
                        w = tabScroll.getWidth();
                if (left < x) tabScroll.smoothScrollTo(left, 0);
                else if (right > x + w) tabScroll.smoothScrollTo(right - w, 0);
            });
        }
        final int pads = NtrGameActivity.controllerConnected() ? View.VISIBLE : View.GONE;
        tabLeft.setVisibility(pads);
        tabRight.setVisibility(pads);
    }

    private void buildFooter() {
        final SpannableStringBuilder s = new SpannableStringBuilder();
        if (NtrGameActivity.controllerConnected()) {
            hint(s, "A", "Choose");
            hint(s, "B", page.equals(MenuRows.MAIN) ? "Close" : "Back");
            hint(s, "L R", "Tabs");
            if (tab == MenuRows.STATES) {
                hint(s, "X", "Save");
                hint(s, "Y", "Load");
            }
            hint(s, "START", "Resume");
        } else {
            s.append(page.equals(MenuRows.MAIN) ? "Tap a row to change it. Tap outside the menu to close it."
                                                : "Back returns to " + MenuRows.TABS[tab] + ".");
        }
        footer.setText(s);
    }

    private void hint(SpannableStringBuilder s, String button, String verb) {
        if (s.length() > 0) s.append("    ");
        final int at = s.length();
        s.append(button);
        s.setSpan(new ForegroundColorSpan(BRASS), at, s.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new StyleSpan(Typeface.BOLD), at, s.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.append(" ").append(verb);
    }

    private void switchTab(int by) {
        final List<Integer> shown = shownTabs();
        int i = shown.indexOf(tab);
        if (i < 0) i = 0;
        showTab(shown.get((i + by + shown.size()) % shown.size()));
    }

    private void showTab(int t) {
        if (root == null || (t == tab && page.equals(MenuRows.MAIN))) return;
        tab = t;
        page = MenuRows.MAIN;
        rebuild(null);
    }

    // ---- the pictures from the player's ROM (rom_art.hpp); drawn ones when there are none -------------------------

    private static Bitmap[] pictures;  // the emblem's frames 0-2 (the hourglass's sand), the pointer 3

    private static Bitmap picture(int slot) {
        if (pictures == null) {
            final Bitmap[] got = new Bitmap[4];
            boolean any = false;
            for (int i = 0; i < got.length; i++) {
                int[] p = null;
                try {
                    p = NativeInput.nativeMenuPicture(i);
                } catch (UnsatisfiedLinkError e) {
                    // (an older game library: the drawn pictures)
                }
                if (p != null && p.length > 2 && p[0] > 0 && p[1] > 0 && p.length == 2 + p[0] * p[1]) {
                    got[i] = Bitmap.createBitmap(p, 2, p[0], p[0], p[1], Bitmap.Config.ARGB_8888);
                    any = true;
                }
            }
            if (!any) return null;  // (not read yet: asked again next time)
            pictures = got;
        }
        return pictures[slot];
    }

    private static int emblemFrames() {
        int n = 0;
        while (n < 3 && picture(n) != null) n++;
        return n;
    }

    private int emblemFrame;

    private void showEmblem() {
        final Bitmap b = picture(emblemFrame);
        emblem.setImageDrawable(b != null ? pixels(b) : new DrawnEmblem());
    }

    private Drawable pixels(Bitmap b) {
        final BitmapDrawable d = new BitmapDrawable(activity.getResources(), b);
        d.setFilterBitmap(false);  // (the DS's pixels, square)
        return d;
    }

    /** The menu's own emblem: a compass (Phantom Hourglass) or a signal (Spirit Tracks), as on PC without ROM art. */
    private final class DrawnEmblem extends Drawable {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        @Override public void draw(Canvas c) {
            final Rect b = getBounds();
            final float s = Math.min(b.width(), b.height()), cx = b.exactCenterX(), cy = b.exactCenterY();
            if (st) {
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(MUTED);
                c.drawRect(cx - s * 0.04f, cy, cx + s * 0.04f, cy + s * 0.46f, paint);
                final RectF head = new RectF(cx - s * 0.18f, cy - s * 0.46f, cx + s * 0.18f, cy + s * 0.08f);
                paint.setColor(CHIP);
                c.drawRoundRect(head, s * 0.08f, s * 0.08f, paint);
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(s * 0.04f);
                paint.setColor(EDGE);
                c.drawRoundRect(head, s * 0.08f, s * 0.08f, paint);
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(accent);
                c.drawCircle(cx, cy - s * 0.30f, s * 0.09f, paint);
                paint.setColor(0xFF3A4652);
                c.drawCircle(cx, cy - s * 0.08f, s * 0.09f, paint);
                return;
            }
            final float r = s * 0.42f;
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(s * 0.06f);
            paint.setColor(accent);
            c.drawCircle(cx, cy, r, paint);
            paint.setStyle(Paint.Style.FILL);
            final Path north = new Path();
            north.moveTo(cx, cy - r * 0.8f);
            north.lineTo(cx - r * 0.24f, cy);
            north.lineTo(cx + r * 0.24f, cy);
            north.close();
            paint.setColor(BRASS);
            c.drawPath(north, paint);
            final Path south = new Path();
            south.moveTo(cx, cy + r * 0.8f);
            south.lineTo(cx - r * 0.24f, cy);
            south.lineTo(cx + r * 0.24f, cy);
            south.close();
            paint.setColor(MUTED);
            c.drawPath(south, paint);
            paint.setColor(INK);
            c.drawCircle(cx, cy, s * 0.05f, paint);
        }

        @Override public void setAlpha(int alpha) { paint.setAlpha(alpha); }

        @Override public void setColorFilter(ColorFilter f) { paint.setColorFilter(f); }

        @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    }

    /** The row pointer: the ROM's (the fairy, the flute) or a brass arrow. */
    private View pointerView() {
        final Bitmap b = picture(3);
        if (b != null) {
            final ImageView v = new ImageView(activity);
            v.setScaleType(ImageView.ScaleType.FIT_CENTER);
            v.setImageDrawable(pixels(b));
            return v;
        }
        final TextView t = text("▶", 11, BRASS);
        t.setGravity(Gravity.CENTER);
        return t;
    }

    /** Every 0.9 s while open: the FPS, and the hourglass's next frame. */
    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (root == null) return;
            fpsText.setText(fps());
            final int frames = emblemFrames();
            if (frames > 1) {
                emblemFrame = (emblemFrame + 1) % frames;
                showEmblem();
            }
            handler.postDelayed(this, TICK_MS);
        }
    };

    // ---- the rows ---------------------------------------------------------------------------------------------------

    interface OnToggle { void set(boolean on); }

    interface OnChoice { void pick(int index); }

    /** A row shown: what the controller moves between. */
    private final class Item {
        final String key;
        String id;  // the key, or key/n where one key has several rows (focus comes back to it after a rebuild)
        final LinearLayout view;
        String label = "";
        View edge, pointer;
        TextView name, helpView, value;
        boolean enabled = true, focusable = true;
        Runnable activate;   // A, or a tap
        IntConsumer step;    // Left / Right (null: none)
        int grid = -1;       // a save slot's card: its place in the grid
        List<TextView> buttons;  // a row of buttons: Left / Right picks one, A presses it
        boolean[] buttonOn;
        int button;

        Item(String key, LinearLayout view) {
            this.key = key;
            this.id = key;
            this.view = view;
        }

        Item help(String text) {
            if (helpView != null) {
                helpView.setText(text);
                helpView.setVisibility(text == null || text.isEmpty() ? View.GONE : View.VISIBLE);
            }
            return this;
        }

        /** Greyed out; `why` in its help. */
        Item disable(String why) {
            enabled = false;
            if (name != null) name.setTextColor(DISABLED);
            if (value != null) value.setTextColor(DISABLED);
            if (why != null) help(why);
            return this;
        }

        Item id(String suffix) {
            id = key + "/" + suffix;
            return this;
        }
    }

    /** Rebuilds the tab with the new values, in place: the focus stays on its row, the list where it was. */
    private void refresh() {
        if (root == null) return;
        final String id = focus >= 0 && focus < items.size() ? items.get(focus).id : null;
        final int y = scroll.getScrollY();
        build();
        focus = -1;
        final int at = indexOf(id);
        setFocus(at >= 0 ? at : firstFocusable(), false);
        scroll.post(() -> {
            scroll.scrollTo(0, y);
            reveal();
        });
    }

    /** Builds a tab or page anew, the focus on the row `id` (null: the first). */
    private void rebuild(String id) {
        build();
        focus = -1;
        final int at = indexOf(id);
        setFocus(at >= 0 ? at : firstFocusable(), false);
        scroll.post(() -> {
            scroll.scrollTo(0, 0);
            reveal();
        });
    }

    private int indexOf(String id) {
        if (id == null) return -1;
        for (int i = 0; i < items.size(); i++)
            if (items.get(i).id.equals(id)) return i;
        return -1;
    }

    private int firstFocusable() { return nextFocusable(-1, +1); }

    private int nextFocusable(int from, int by) {
        for (int i = from + by; i >= 0 && i < items.size(); i += by)
            if (items.get(i).focusable) return i;
        return -1;
    }

    private void build() {
        items.clear();
        lastSection = null;
        buildTabs();
        list.removeAllViews();
        switch (tab) {
            case MenuRows.GAME: gameTab(list); break;
            case MenuRows.DISPLAY: displayTab(list); break;
            case MenuRows.GRAPHICS: graphicsTab(list); break;
            case MenuRows.CONTROLS:
                if (page.equals(MenuRows.PAD)) padPage(list);
                else if (page.equals(MenuRows.TOUCH)) touchPage(list);
                else controlsTab(list);
                break;
            case MenuRows.STATES: statesTab(list); break;
            case MenuRows.TROPHIES: trophiesTab(list); break;
            case MenuRows.DEV: devTab(list); break;
            default: infoTab(list); break;
        }
        if (page.equals(MenuRows.MAIN)) note(list, MenuRows.TAB_INTROS[tab]);
        buildFooter();
    }

    private void setFocus(int index, boolean reveal) {
        if (focus >= 0 && focus < items.size()) paint(items.get(focus), false);
        focus = index >= 0 && index < items.size() ? index : -1;
        if (focus < 0) return;
        paint(items.get(focus), true);
        if (reveal) reveal();
    }

    private void paint(Item it, boolean on) {
        if (it.grid >= 0) {
            if (on) {
                final GradientDrawable frame = new GradientDrawable();
                frame.setCornerRadius(px(8));
                frame.setStroke(px(3), BRASS);
                it.view.setForeground(frame);
            } else {
                it.view.setForeground(null);
            }
            return;
        }
        it.view.setBackgroundColor(on ? SELECTION : 0);
        if (it.edge != null) it.edge.setVisibility(on ? View.VISIBLE : View.INVISIBLE);
        if (it.pointer != null) it.pointer.setVisibility(on ? View.VISIBLE : View.INVISIBLE);
        if (it.buttons != null) paintButtons(it, on);
    }

    /** The focused row into view (the list scrolls). */
    private void reveal() {
        if (focus < 0 || focus >= items.size() || scroll == null) return;
        final View v = items.get(focus).view;
        final Rect r = new Rect();
        v.getDrawingRect(r);
        if (v.getParent() == null) return;
        scroll.offsetDescendantRectToMyCoords(v, r);
        final int top = scroll.getScrollY(), h = scroll.getHeight(), margin = px(24);
        if (r.top - margin < top) scroll.smoothScrollTo(0, Math.max(0, r.top - margin));
        else if (r.bottom + margin > top + h) scroll.smoothScrollTo(0, r.bottom + margin - h);
    }

    private void section(LinearLayout list, String name) {
        lastSection = name;
        final LinearLayout line = new LinearLayout(activity);
        line.setGravity(Gravity.CENTER_VERTICAL);
        line.setPadding(px(16), px(16), px(14), px(4));
        final TextView t = text(name, 12, MUTED);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setLetterSpacing(0.08f);
        line.addView(t);
        final View rule = new View(activity);
        rule.setBackgroundColor(EDGE);
        final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, px(1), 1);
        lp.setMargins(px(10), 0, 0, 0);
        line.addView(rule, lp);
        list.addView(line);
    }

    private void note(LinearLayout list, String s) {
        final TextView t = text(s, 12, MUTED);
        t.setPadding(px(16), px(14), px(16), 0);
        list.addView(t);
    }

    private String badgeOf(MenuRows.Row def) {
        if (def == null) return "";
        // (A GPU renderer or a new width starts the game again where you are: the phone's own badge.)
        if (def.key.equals("graphics.renderer") || def.key.equals("graphics.wide")) return "RESTARTS GAME";
        return def.badge.equals("PHONE") ? "" : def.badge;
    }

    /**
     * A row: the brass edge and the pointer (shown while it has the focus), its label and badge, its help under them,
     * and its control at the right (or under the help: `below`). `def` null: a row of the tab's own (STATES).
     */
    private Item rowOf(LinearLayout list, MenuRows.Row def, String key, String label, View control, boolean below) {
        if (def != null) {
            String s = def.section;
            if (s.equals("VEHICLE BUTTONS")) s = st ? "TRAIN BUTTONS" : "SHIP BUTTONS";
            if (!s.isEmpty() && !s.equals(lastSection)) section(list, s);
        }
        final String shown = label != null ? label : def != null ? def.label : "";
        final LinearLayout v = new LinearLayout(activity);
        v.setGravity(Gravity.CENTER_VERTICAL);
        v.setMinimumHeight(px(48));
        v.setPadding(0, px(6), px(12), px(6));
        final View edge = new View(activity);
        edge.setBackgroundColor(BRASS);
        edge.setVisibility(View.INVISIBLE);
        v.addView(edge, new LinearLayout.LayoutParams(px(3), ViewGroup.LayoutParams.MATCH_PARENT));
        final View pointer = pointerView();
        pointer.setVisibility(View.INVISIBLE);
        final LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(px(20), px(20));
        plp.setMargins(px(6), 0, px(6), 0);
        v.addView(pointer, plp);

        final LinearLayout body = new LinearLayout(activity);
        body.setOrientation(LinearLayout.VERTICAL);
        final LinearLayout top = new LinearLayout(activity);
        top.setGravity(Gravity.CENTER_VERTICAL);
        final TextView name = text(shown, 16, TEXT);
        name.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        top.addView(name, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        final String badge = badgeOf(def);
        if (!badge.isEmpty()) {
            final TextView b = text(badge, 10, INK);
            b.setTypeface(Typeface.DEFAULT_BOLD);
            b.setPadding(px(6), px(1), px(6), px(1));
            b.setBackground(rounded(BRASS, 4));
            final LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            blp.setMargins(px(8), 0, 0, 0);
            top.addView(b, blp);
        }
        body.addView(top);
        final TextView help = text(def != null ? def.help : "", 12, MUTED);
        help.setVisibility(help.getText().length() == 0 ? View.GONE : View.VISIBLE);
        help.setPadding(0, px(2), 0, 0);
        body.addView(help);
        if (control != null && below) {
            final LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            clp.setMargins(0, px(6), 0, 0);
            body.addView(control, clp);
        }
        v.addView(body, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        if (control != null && !below) {
            final LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            clp.setMargins(px(10), 0, 0, 0);
            v.addView(control, clp);
        }
        list.addView(v, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        final Item it = new Item(key, v);
        it.label = shown;
        it.edge = edge;
        it.pointer = pointer;
        it.name = name;
        it.helpView = help;
        final int index = items.size();
        items.add(it);
        v.setOnClickListener(x -> {
            setFocus(index, false);
            if (it.enabled && it.activate != null) it.activate.run();
        });
        v.setContentDescription(shown);
        return it;
    }

    private Item row(LinearLayout list, String key, String label, View control, boolean below) {
        return rowOf(list, MenuRows.get(key), key, label, control, below);
    }

    private Item toggleRow(LinearLayout list, String key, String label, boolean on, OnToggle set) {
        final TextView pill = text(on ? "ON" : "OFF", 12, on ? INK : OFF);
        pill.setTypeface(Typeface.DEFAULT_BOLD);
        pill.setGravity(Gravity.CENTER);
        pill.setMinWidth(px(52));
        pill.setPadding(px(10), px(5), px(10), px(5));
        pill.setBackground(on ? rounded(ON_GREEN, 13) : outlined(CHIP, EDGE, 13));
        final Item it = row(list, key, label, pill, false);
        it.value = pill;
        it.activate = () -> {
            set.set(!on);
            refresh();
        };
        it.step = d -> it.activate.run();
        it.view.setContentDescription(it.label + ", " + (on ? "on" : "off"));
        return it;
    }

    private static int nextChoice(int from, int by, int count, boolean[] enabled) {
        for (int i = from + by; i >= 0 && i < count; i += by)
            if (enabled == null || enabled[i]) return i;
        return -1;
    }

    /** ‹ value ›: Left / Right (or the arrows) step through the choices; A (or a tap) lists them. */
    private Item choiceRow(LinearLayout list, String key, String label, String[] names, int chosen, boolean[] enabled,
                           OnChoice pick) {
        final int sel = Math.max(0, Math.min(names.length - 1, chosen));
        final LinearLayout box = new LinearLayout(activity);
        box.setGravity(Gravity.CENTER_VERTICAL);
        final TextView left = arrow("‹"), right = arrow("›");
        final TextView value = text(names[sel], 13, TEXT);
        value.setTypeface(Typeface.DEFAULT_BOLD);
        value.setGravity(Gravity.CENTER);
        value.setSingleLine(true);
        value.setMinWidth(px(92));
        value.setPadding(px(10), px(6), px(10), px(6));
        value.setBackground(outlined(CHIP, EDGE, 6));
        box.addView(left);
        box.addView(value);
        box.addView(right);
        final Item it = row(list, key, label, box, false);
        it.value = value;
        it.step = d -> {
            final int to = nextChoice(sel, d, names.length, enabled);
            if (to < 0) return;
            pick.pick(to);
            refresh();
        };
        it.activate = () -> chooseDialog(it.label, names, sel, enabled, i -> {
            pick.pick(i);
            refresh();
        });
        final int index = items.size() - 1;
        left.setOnClickListener(v -> {
            setFocus(index, false);
            if (it.enabled) it.step.accept(-1);
        });
        right.setOnClickListener(v -> {
            setFocus(index, false);
            if (it.enabled) it.step.accept(+1);
        });
        value.setOnClickListener(v -> {
            setFocus(index, false);
            if (it.enabled) it.activate.run();
        });
        left.setVisibility(nextChoice(sel, -1, names.length, enabled) >= 0 ? View.VISIBLE : View.INVISIBLE);
        right.setVisibility(nextChoice(sel, +1, names.length, enabled) >= 0 ? View.VISIBLE : View.INVISIBLE);
        it.view.setContentDescription(it.label + ", " + names[sel]);
        return it;
    }

    private TextView arrow(String s) {
        final TextView a = text(s, 22, accent);
        a.setTypeface(Typeface.DEFAULT_BOLD);
        a.setPadding(px(10), 0, px(10), px(2));
        return a;
    }

    private void chooseDialog(String title, String[] names, int sel, boolean[] enabled, OnChoice pick) {
        final List<Integer> index = new ArrayList<>();
        final List<String> shown = new ArrayList<>();
        int checked = -1;
        for (int i = 0; i < names.length; i++) {
            if (enabled != null && !enabled[i]) continue;
            if (i == sel) checked = index.size();
            index.add(i);
            shown.add(names[i]);
        }
        new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(title)
                .setSingleChoiceItems(shown.toArray(new String[0]), checked, (d, w) -> {
                    d.dismiss();
                    if (index.get(w) != sel) pick.pick(index.get(w));
                })
                .setNegativeButton("Cancel", null)
                .show();
    }

    /** A row that does something (A, or a tap); `value` at the right (null: an arrow). */
    private Item actionRow(LinearLayout list, String key, String label, String value, boolean danger, Runnable run) {
        final TextView v = value != null ? text(value, 13, MUTED) : arrow("›");
        final Item it = row(list, key, label, v, false);
        if (danger) it.name.setTextColor(DANGER);
        it.activate = run;
        return it;
    }

    /** A row that opens a page of its tab (B comes back). */
    private Item pageRow(LinearLayout list, String key, String label, String to) {
        return actionRow(list, key, label, null, false, () -> {
            page = to;
            rebuild(null);
        });
    }

    /** ‹ value ›, then A does it: Left / Right pick (wrapping), A runs. */
    private Item stepperRow(LinearLayout list, String key, String label, String value, boolean more, IntConsumer move,
                            Runnable run) {
        final LinearLayout box = new LinearLayout(activity);
        box.setGravity(Gravity.CENTER_VERTICAL);
        final TextView left = arrow("‹"), right = arrow("›");
        final TextView v = text(value, 13, TEXT);
        v.setTypeface(Typeface.DEFAULT_BOLD);
        v.setMaxLines(2);
        v.setPadding(px(10), px(6), px(10), px(6));
        v.setBackground(outlined(CHIP, EDGE, 6));
        box.addView(left);
        box.addView(v, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        box.addView(right);
        final Item it = row(list, key, label, box, true);
        it.value = v;
        ((LinearLayout.LayoutParams) box.getLayoutParams()).width = ViewGroup.LayoutParams.MATCH_PARENT;
        it.activate = run;
        it.step = more ? d -> {
            move.accept(d);
            refresh();
        } : null;
        final int index = items.size() - 1;
        left.setOnClickListener(x -> {
            setFocus(index, false);
            if (it.enabled && it.step != null) it.step.accept(-1);
        });
        right.setOnClickListener(x -> {
            setFocus(index, false);
            if (it.enabled && it.step != null) it.step.accept(+1);
        });
        left.setVisibility(more ? View.VISIBLE : View.INVISIBLE);
        right.setVisibility(more ? View.VISIBLE : View.INVISIBLE);
        it.view.setContentDescription(it.label + ", " + value);
        return it;
    }

    /** A row of buttons under its label: Left / Right pick one, A presses it (or tap it). */
    private Item buttonsRow(LinearLayout list, String key, String label, String[] names, boolean[] enabled,
                            OnChoice press) {
        return buttons(list, MenuRows.get(key), key, label, names, enabled, press);
    }

    private Item buttons(LinearLayout list, MenuRows.Row def, String key, String label, String[] names,
                         boolean[] enabled, OnChoice press) {
        final LinearLayout box = new LinearLayout(activity);
        final List<TextView> views = new ArrayList<>();
        for (int i = 0; i < names.length; i++) {
            final TextView b = text(names[i], 13, TEXT);
            b.setTypeface(Typeface.DEFAULT_BOLD);
            b.setGravity(Gravity.CENTER);
            b.setSingleLine(true);
            b.setPadding(px(12), px(8), px(12), px(8));
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.setMargins(i == 0 ? 0 : px(8), 0, 0, 0);
            box.addView(b, lp);
            views.add(b);
        }
        final Item it = rowOf(list, def, key, label, box, true);
        it.buttons = views;
        it.buttonOn = new boolean[names.length];
        for (int i = 0; i < names.length; i++) it.buttonOn[i] = enabled == null || enabled[i];
        it.button = Math.max(0, nextChoice(-1, +1, names.length, it.buttonOn));
        it.step = d -> {
            final int to = nextChoice(it.button, d, names.length, it.buttonOn);
            if (to >= 0) {
                it.button = to;
                paintButtons(it, true);
            }
        };
        it.activate = () -> {
            if (it.buttonOn[it.button]) press.pick(it.button);
        };
        final int index = items.size() - 1;
        for (int i = 0; i < views.size(); i++) {
            final int which = i;
            if (it.buttonOn[i]) views.get(i).setOnClickListener(x -> {
                setFocus(index, false);
                it.button = which;
                press.pick(which);
            });
        }
        it.enabled = nextChoice(-1, +1, names.length, it.buttonOn) >= 0;
        paintButtons(it, false);
        return it;
    }

    private void paintButtons(Item it, boolean focused) {
        for (int i = 0; i < it.buttons.size(); i++) {
            final TextView b = it.buttons.get(i);
            final boolean on = it.buttonOn[i];
            b.setTextColor(on ? TEXT : DISABLED);
            b.setBackground(focused && i == it.button && on ? outlined(TAB_BG, BRASS, 6)
                                                            : outlined(on ? TAB_BG : CHIP, EDGE, 6));
        }
    }

    /** Facts (INFO): the value under the label; the controller passes over it. */
    private Item infoRow(LinearLayout list, String key, String label, String value) {
        final TextView v = text(value, 13, HELP_TEXT);
        final Item it = row(list, key, label, v, true);
        it.focusable = false;
        it.view.setContentDescription(it.label + ", " + value);
        return it;
    }

    /** A button binding: its button at the right; A (or a tap) waits for the new one. */
    private Item captureRow(LinearLayout list, String key, String label, String value, Runnable capture) {
        final TextView v = text(value, 13, TEXT);
        v.setTypeface(Typeface.DEFAULT_BOLD);
        v.setPadding(px(10), px(6), px(10), px(6));
        v.setBackground(outlined(CHIP, EDGE, 6));
        final Item it = row(list, key, label, v, false);
        it.value = v;
        it.activate = capture;
        it.view.setContentDescription(it.label + ", " + value);
        return it;
    }

    /** Asks first; Cancel has the focus (a stray A changes nothing). */
    private void confirm(String title, String message, String yes, Runnable run) {
        final AlertDialog d = new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(title)
                .setMessage(message)
                .setPositiveButton(yes, (x, w) -> run.run())
                .setNegativeButton("Cancel", null)
                .show();
        final View cancel = d.getButton(AlertDialog.BUTTON_NEGATIVE);
        if (cancel != null) cancel.requestFocus();
    }

    // ---- GAME -------------------------------------------------------------------------------------------------------

    private int fluteSong;

    private void gameTab(LinearLayout list) {
        actionRow(list, "game.resume", null, null, false, this::close);
        actionRow(list, "game.report", null, null, false, () -> BugReport.share(activity, cfg));
        actionRow(list, "game.quit", null, null, true, () -> {
            close();
            activity.onBackPressed();  // (it asks first)
        });

        final boolean eur = LauncherLook.isEuropeRom(gameFilesDir(), cfg.romRelPath, cfg.europeGameCode);
        final String[] values = eur ? new String[] {"auto", "en", "fr", "de", "it", "es"}
                                    : new String[] {"auto", "en", "fr", "es"};
        final String[] names = eur ? new String[] {"Auto", "English", "French", "German", "Italian", "Spanish"}
                                   : new String[] {"Auto", "English", "French", "Spanish"};
        final String now = prefs.getString("language", "auto");
        int chosen = 0;
        for (int i = 0; i < values.length; i++) if (values[i].equals(now)) chosen = i;
        choiceRow(list, "game.language", null, names, chosen, null,
                i -> prefs.edit().putString("language", values[i]).apply());
        actionRow(list, "game.lid", null, null, false, () -> {
            close();
            NativeInput.nativePulseLid();
        });
        toggleRow(list, "game.menu_pause", null, menuPause(), on -> {
            prefs.edit().putBoolean("menu_pause", on).apply();
            NativeInput.nativeSetMenuHold(on);  // (the menu is open: at once)
        });

        if (ph) {
            toggleRow(list, "ship.controls", null, prefs.getBoolean("ship_controls", true), on -> {
                prefs.edit().putBoolean("ship_controls", on).apply();
                sendShipOptions(prefs);
            });
        }
        if (st) {
            toggleRow(list, "train.controls", null, prefs.getBoolean("train_controls", true), on -> {
                prefs.edit().putBoolean("train_controls", on).apply();
                sendTrainOptions(prefs);
            });
            toggleRow(list, "train.detent", null, prefs.getBoolean("reverse_detent", true), on -> {
                prefs.edit().putBoolean("reverse_detent", on).apply();
                sendTrainOptions(prefs);
            });
            toggleRow(list, "train.queue", null, prefs.getBoolean("queued_switches", true), on -> {
                prefs.edit().putBoolean("queued_switches", on).apply();
                sendTrainOptions(prefs);
            });
            toggleRow(list, "train.touch", null, prefs.getBoolean("vehicle_touch", true), on -> {
                prefs.edit().putBoolean("vehicle_touch", on).apply();
                pad.sendVehicleOverlay();
            });
            toggleRow(list, "train.classic_stylus", null, prefs.getBoolean("classic_stylus", false), on -> {
                prefs.edit().putBoolean("classic_stylus", on).apply();
                pad.sendVehicleOverlay();
            });
            toggleRow(list, "train.throttle_left", null, prefs.getBoolean("throttle_left", false), on -> {
                prefs.edit().putBoolean("throttle_left", on).apply();
                pad.sendVehicleOverlay();
            });
            toggleRow(list, "flute.duet", null, pad.autoDuet(), pad::setAutoDuet);
            final String[] songs = DsPad.SONG_LABELS;
            fluteSong = Math.max(0, Math.min(songs.length - 1, fluteSong));
            final Item song = stepperRow(list, "flute.song", null, songs[fluteSong], true,
                    d -> fluteSong = (fluteSong + d + songs.length) % songs.length, () -> {
                        NativeInput.nativePlayFluteSong(fluteSong);
                        close();
                    });
            if (!NativeInput.nativeFluteActive())
                song.disable("Left and Right pick a song; A plays it and closes the menu. Only while the flute is out: "
                        + "take it out first.");
        }
    }

    // ---- DISPLAY ----------------------------------------------------------------------------------------------------

    private void displayTab(LinearLayout list) {
        choiceRow(list, "display.screen", null, new String[] {"Touch screen", "Top screen", "Both"}, pad.screen(), null,
                pad::setScreen);
        toggleRow(list, "display.portrait", null, activity.portrait(), on -> {
            close();
            activity.setPortrait(on);
        });
        // Dual-screen handhelds: one DS screen on each display (DualDisplay). Only with a second display.
        final DualDisplay dual = activity.dualDisplay();
        final String found = DualDisplay.found(activity);
        if (found != null) {
            toggleRow(list, "display.dual", null, DualDisplay.enabled(prefs), on -> {
                prefs.edit().putBoolean(DualDisplay.PREF_ON, on).apply();
                if (dual != null) dual.update();
            }).help("One DS screen on each display (found: " + found + "). Off leaves the second display to other "
                    + "apps.");
            if (DualDisplay.enabled(prefs)) {
                choiceRow(list, "display.second_shows", null, new String[] {"Touch screen", "Top screen"},
                        DualDisplay.shows(prefs), null, i -> {
                            prefs.edit().putInt(DualDisplay.PREF_SHOWS, i).apply();
                            if (dual != null) dual.update();
                        });
            }
        }
        choiceRow(list, "display.picture", null, new String[] {"Sharp", "Smooth"}, prefs.getBoolean("smooth", false)
                ? 1 : 0, null, i -> {
                    prefs.edit().putBoolean("smooth", i == 1).apply();
                    NativeInput.nativeSetSmooth(i == 1);
                });
        toggleRow(list, "display.hd_text", null, prefs.getBoolean("hd_text", false), on -> {
            prefs.edit().putBoolean("hd_text", on).apply();
            NativeInput.nativeSetHdText(on);
        });
        toggleRow(list, "display.subtitles", null, prefs.getBoolean("subtitles", false), on -> {
            prefs.edit().putBoolean("subtitles", on).apply();
            NativeInput.nativeSetSubtitles(on);
        });
        toggleRow(list, "display.minimap", null, pad.groupOn("map"), on -> pad.setGroup("map", on));
        toggleRow(list, "display.fps", null, prefs.getBoolean("fps", false), on -> {
            prefs.edit().putBoolean("fps", on).apply();
            activity.setFpsShown(on);
        });
    }

    // ---- GRAPHICS ---------------------------------------------------------------------------------------------------

    private void graphicsTab(LinearLayout list) {
        // Software, OpenGL (melonDS's OpenGL renderer: much faster on weak phones such as the LG V30, but its 3D can
        // flicker in some scenes) or Compute (accurate). If a driver's compute feature is missing, the runtime falls
        // back to OpenGL automatically; if graphics cannot start at all, it falls back to software.
        final boolean graphicsFailed = NativeInput.nativeGpuFailed();
        final boolean computeFailed = !graphicsFailed && NativeInput.nativeComputeFailed();
        final boolean hardware = prefs.getBoolean("gpu", cfg.gpuDefault) && !graphicsFailed;
        final boolean software = !hardware;
        final boolean opengl = hardware && (computeFailed || !prefs.getBoolean("compute", true));
        final int scale = Math.min(4, prefs.getInt("scale", 2));
        final int current = software ? 0 : opengl ? 1 : 2;
        final Item renderer = choiceRow(list, "graphics.renderer", null, new String[] {"Software", "OpenGL", "Compute"},
                current, null, i -> {
                    final boolean useHardware = i > 0;
                    final boolean useCompute = i == 2;
                    prefs.edit().putBoolean("gpu", useHardware).putBoolean("compute", useCompute)
                            .putInt("scale", Math.min(4, prefs.getInt("scale", 2))).apply();
                    if (useHardware) {
                        // A GPU renderer made in a running game can fail on some drivers (LG V30, Adreno 540: "Output
                        // oFlags location ... exceeds max allowed" at link, 2026-11-03), and the game then falls back to
                        // software for the rest of the run. At launch it starts fine: continue from here in a fresh game.
                        close();
                        activity.restartWithResume();
                        return;
                    }
                    NativeInput.nativeSetCompute(false);
                    NativeInput.nativeSetVideo(false, 1);
                    NativeInput.nativeSetWide(0);
                    pad.setWide(0);
                });
        // (each GPU choice restarts, so a failed start this run is no reason to grey it)
        if (graphicsFailed) renderer.help("Hardware rendering could not start; the DS software renderer is active. "
                + "A GPU renderer starts the game again where you are.");
        else if (computeFailed) renderer.help("Compute is unavailable on this phone; the OpenGL renderer is drawing "
                + "the game.");
        else if (cfg.openglNote != null && !cfg.openglNote.isEmpty())
            renderer.help(MenuRows.get("graphics.renderer").help + " " + cfg.openglNote);

        final int[] scales = {1, 2, 4};
        int chosen = 0;
        for (int i = 1; i < scales.length; i++) if (hardware && scales[i] == scale) chosen = i;
        final Item resolution = choiceRow(list, "graphics.resolution", null, new String[] {"1x", "2x", "4x"}, chosen,
                new boolean[] {software, hardware, hardware}, i -> {
                    prefs.edit().putInt("scale", scales[i]).apply();
                    NativeInput.nativeSetVideo(true, scales[i]);
                });
        if (software) resolution.disable("Software runs at the DS's own resolution (1x). OpenGL and Compute draw "
                + "larger, up to 4x on a phone.");

        final int textures = Math.max(0, Math.min(3, prefs.getInt("textures", 0)));
        final Item tex = choiceRow(list, "graphics.textures", null, new String[] {"Pixels", "Smooth", "Sharp", "xBR"},
                textures, null, i -> {
                    prefs.edit().putInt("textures", i).apply();
                    NativeInput.nativeSetTextures(i);
                });
        if (!opengl) tex.disable("The OpenGL renderer's: " + MenuRows.get("graphics.textures").help);

        final int fixes = Math.max(0, Math.min(3, prefs.getInt("fixes", 0)));
        choiceRow(list, "graphics.fixes", null, new String[] {"Off", "Seams", "Warp", "Both"},
                hardware ? fixes : (fixes & 2), new boolean[] {true, hardware, true, hardware}, i -> {
                    prefs.edit().putInt("fixes", i).apply();
                    NativeInput.nativeSetFixes(i);
                });
        // The 3D at 60 fps (a test, off by default): the game draws its 3D at 30 fps; each new scene is first shown
        // blended with the one before. Each blended scene is built a second time, which weak phones feel.
        choiceRow(list, "graphics.frame_rate", null, new String[] {"30 fps", "60 fps"},
                prefs.getBoolean("interpolate", false) ? 1 : 0, null, i -> {
                    prefs.edit().putBoolean("interpolate", i == 1).apply();
                    NativeInput.nativeSetInterpolate(i == 1);
                });

        final boolean wideAvailable = prefs.getBoolean("gpu", cfg.gpuDefault) && !NativeInput.nativeGpuFailed();
        final int wideMode = prefs.getBoolean("wide", false) ? Math.max(1, Math.min(3, prefs.getInt("wide_mode", 1)))
                                                              : 0;
        final int[] wideModes = {0, 3, 1, 2};  // the choices: 4:3 (off), 16:10, 16:9, 21:9
        int wideChosen = 0;
        for (int i = 0; i < wideModes.length; i++) if (wideModes[i] == wideMode) wideChosen = i;
        final Item wide = choiceRow(list, "graphics.wide", null, new String[] {"4:3", "16:10", "16:9", "21:9"},
                wideChosen, new boolean[] {true, wideAvailable, wideAvailable, wideAvailable}, i -> {
                    final int mode = wideAvailable ? wideModes[i] : 0;
                    if (mode == wideMode) return;
                    prefs.edit().putBoolean("wide", mode != 0).putInt("wide_mode", mode == 0 ? 1 : mode).apply();
                    if (wideAvailable) {  // a new width makes a new GPU renderer: same as a renderer change (above)
                        close();
                        activity.restartWithResume();
                        return;
                    }
                    NativeInput.nativeSetWide(mode);
                    pad.setWide(mode);
                });
        if (cfg.wideHelp != null && !cfg.wideHelp.isEmpty()) wide.help(cfg.wideHelp);
    }

    // ---- CONTROLS ---------------------------------------------------------------------------------------------------

    private void controlsTab(LinearLayout list) {
        choiceRow(list, "controls.mode", null, new String[] {"Auto", "Controller", "Touch"}, prefs.getInt("pad_mode", 0),
                null, i -> {
                    prefs.edit().putInt("pad_mode", i).apply();
                    NativeInput.nativeSetPadMode(i);
                    pad.setMode(i);
                });
        toggleRow(list, "controls.pad_play", null, prefs.getBoolean("pad_play", true), on -> {
            prefs.edit().putBoolean("pad_play", on).apply();
            NativeInput.nativeSetPadPlay(on);
        }).help(cfg.buttonActionsHelp);
        choiceRow(list, "controls.stick", null, new String[] {"D-pad", "Analog"}, pad.stickMode() ? 1 : 0, null,
                i -> pad.setStickMode(i == 1));
        choiceRow(list, "controls.pointer_speed", null, new String[] {"Slow", "Normal", "Fast"},
                prefs.getInt("pointer_speed", 1), null, i -> {
                    prefs.edit().putInt("pointer_speed", i).apply();
                    NativeInput.nativeSetPointerSpeed(i);
                });
        toggleRow(list, "controls.choice_select", null, prefs.getBoolean("choice_select", true), on -> {
            prefs.edit().putBoolean("choice_select", on).apply();
            NativeInput.nativeSetChoiceSelect(on);
        });
        choiceRow(list, "controls.aim_mode", null, new String[] {"Item-aware", "Classic pointer"},
                prefs.getInt("aim_mode", 0), null, i -> {
                    prefs.edit().putInt("aim_mode", i).apply();
                    NativeInput.nativeSetAimMode(i);
                });
        choiceRow(list, "controls.aim_speed", null, new String[] {"1", "2", "3", "4", "5"}, prefs.getInt("aim_speed", 2),
                null, i -> {
                    prefs.edit().putInt("aim_speed", i).apply();
                    NativeInput.nativeSetAimSpeed(i);
                });
        choiceRow(list, "controls.item_hold", null, new String[] {"Hold", "Toggle"}, prefs.getInt("item_hold", 0), null,
                i -> {
                    prefs.edit().putInt("item_hold", i).apply();
                    NativeInput.nativeSetItemHold(i);
                });
        final PadMap map = PadMap.parse(prefs.getString(PadMap.PREF, null));
        choiceRow(list, "controls.pad_layout", null, new String[] {"Nintendo", "Xbox", "Custom"}, map.layout(),
                new boolean[] {true, true, false}, i -> {
                    System.arraycopy(i == 0 ? PadMap.NINTENDO : PadMap.XBOX, 0, map.pad, 0, map.pad.length);
                    savePadMap(map);
                });
        pageRow(list, "controls.pad_page", null, MenuRows.PAD);
        actionRow(list, "controls.reset", null, null, true, this::askResetButtons);
        pageRow(list, "controls.touch_page", null, MenuRows.TOUCH);
    }

    /** The Gamepad buttons page: the DS's buttons, then the vehicle's own. */
    private void padPage(LinearLayout list) {
        final PadMap map = PadMap.parse(prefs.getString(PadMap.PREF, null));
        for (int i = 0; i < PadMap.DS_NAMES.length; i++) {
            final int ds = i;
            captureRow(list, "bind.pad." + PadMap.DS_NAMES[i].toLowerCase(Locale.US), null, PadMap.label(map.pad[i]),
                    () -> capturePad(map, ds));
        }
        actionRow(list, "bind.pad_reset", null, null, true, this::askResetButtons);
        final int set = vehicleSet();
        if (set < 0) return;
        final VehicleMap vm = VehicleMap.parse(set, prefs.getString(VehicleMap.pref(set), null));
        final String help = set == VehicleMap.TRAIN
                ? "While the train runs these buttons are its own, whatever they are on foot; the rest work as on "
                + "foot. The triggers move the lever too, the right stick looks around."
                : "While the ship sails these buttons are its own, whatever they are on foot; the rest work as on foot. "
                + "The triggers go and stop too, the right stick looks around, the pointer and A fire where it points.";
        for (int i = 0; i < vm.count(); i++) {
            final int action = i;
            captureRow(list, "bind.vehicle", vm.label(i), PadMap.label(vm.pad[i]), () -> captureVehicle(vm, action))
                    .id(String.valueOf(i)).help(i == 0 ? help : "");
        }
        actionRow(list, "bind.vehicle_reset", "Reset " + (set == VehicleMap.TRAIN ? "train" : "ship") + " buttons",
                null, true, () -> confirm("Reset " + (set == VehicleMap.TRAIN ? "train" : "ship") + " buttons",
                        "Put the vehicle's buttons back as they were at first?", "Reset", () -> {
                            vm.reset();
                            saveVehicleMap(vm);
                        }));
    }

    /** The Touch controls page: the on-screen controls. */
    private void touchPage(LinearLayout list) {
        actionRow(list, "touch.edit", null, null, false, () -> {
            close();
            pad.startEditing();
        });
        for (String[] g : DsPad.GROUPS) {
            final String id = g[0];
            if (id.equals("map")) continue;  // (the minimap itself: Display, Minimap)
            final String label = "mic_sample".equals(id) ? cfg.micSampleLabel : g[1];
            toggleRow(list, "touch.group", label, pad.groupOn(id), on -> pad.setGroup(id, on)).id(id).help("");
        }
        choiceRow(list, "touch.opacity", null, pad.opacityNames(), pad.opacityIndex(), null, pad::setOpacityIndex);
        choiceRow(list, "touch.size", null, new String[] {"Small", "Normal", "Large"}, pad.sizeIndex(), null,
                pad::setSizeIndex);
    }

    private int vehicleSet() { return st ? VehicleMap.TRAIN : ph ? VehicleMap.BOAT : -1; }

    private void askResetButtons() {
        confirm("Reset all buttons", "Put every controller button back as it was at first (the vehicle's too)?",
                "Reset", () -> {
                    final int set = vehicleSet();
                    if (set >= 0) {
                        final VehicleMap vm = VehicleMap.parse(set, prefs.getString(VehicleMap.pref(set), null));
                        vm.reset();
                        prefs.edit().putString(VehicleMap.pref(set), vm.toString()).apply();
                        NativeInput.nativeSetVehicleMap(set, vm.toString());
                    }
                    savePadMap(PadMap.parse(null));
                });
    }

    private void saveVehicleMap(VehicleMap vm) {
        prefs.edit().putString(VehicleMap.pref(vm.set), vm.toString()).apply();
        NativeInput.nativeSetVehicleMap(vm.set, vm.toString());
        refresh();
    }

    /** Waits for the controller button the action becomes; Cancel leaves it as it was. */
    private void captureVehicle(VehicleMap vm, int action) {
        final AlertDialog dialog = new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(vm.label(action))
                .setMessage("Press the controller button for " + vm.label(action) + ".\n\n"
                        + "Another action that had it swaps places with this one.")
                .setNegativeButton("Cancel", null)
                .create();
        dialog.setOnKeyListener((d, keyCode, event) -> {
            if (keyCode == KeyEvent.KEYCODE_BACK && !event.isFromSource(android.view.InputDevice.SOURCE_GAMEPAD)) return false;
            if (event.getAction() != KeyEvent.ACTION_DOWN || event.getRepeatCount() > 0) return true;
            final String id = PadMap.fromKeyCode(keyCode);
            if (id == null) return true;  // (not one that can be bound: keep waiting)
            vm.bind(action, id);
            d.dismiss();
            saveVehicleMap(vm);
            return true;
        });
        dialog.show();
    }

    private void savePadMap(PadMap map) {
        prefs.edit().putString(PadMap.PREF, map.toString()).apply();
        // (On foot: one map for every game)
        ScopedPrefs.putEveryGame(activity, GameRegistry.of(activity), PadMap.PREF, map.toString());
        NativeInput.nativeSetPadMap(map.toString());
        refresh();
    }

    /** Waits for the controller button the DS button becomes; Cancel (or the screen's Back) leaves it as it was. */
    private void capturePad(PadMap map, int ds) {
        final AlertDialog dialog = new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("DS " + PadMap.DS_NAMES[ds])
                .setMessage("Press the controller button for the DS's " + PadMap.DS_NAMES[ds] + ".\n\n"
                        + "A button another DS button had swaps places with this one. L3, R3 and Home keep their own uses.")
                .setNegativeButton("Cancel", null)
                .create();
        dialog.setOnKeyListener((d, keyCode, event) -> {
            if (keyCode == KeyEvent.KEYCODE_BACK && !event.isFromSource(android.view.InputDevice.SOURCE_GAMEPAD)) return false;
            if (event.getAction() != KeyEvent.ACTION_DOWN || event.getRepeatCount() > 0) return true;
            final String id = PadMap.fromKeyCode(keyCode);
            if (id == null) return true;  // (not one that can be bound: keep waiting)
            map.bind(ds, id);
            d.dismiss();
            savePadMap(map);
            return true;
        });
        dialog.show();
    }

    // Phantom Hourglass's Ship controls (bit 1 on), through the same call as the train's (the game knows its own).
    static void sendShipOptions(SharedPreferences prefs) {
        NativeInput.nativeSetTrainOptions(prefs.getBoolean("ship_controls", true) ? 1 : 0);
    }

    static void sendTrainOptions(SharedPreferences prefs) {
        NativeInput.nativeSetTrainOptions((prefs.getBoolean("train_controls", true) ? 1 : 0)
                | (prefs.getBoolean("reverse_detent", true) ? 2 : 0)
                | (prefs.getBoolean("queued_switches", true) ? 4 : 0));
    }

    // ---- STATES -----------------------------------------------------------------------------------------------------

    private File slotFile(int slot, String ext) {
        return new File(new File(gameFilesDir(), "states"), String.format(Locale.US, "slot-%02d.%s", slot, ext));
    }

    /** When the slot was saved, or null if it is empty. */
    private String slotTime(int slot) {
        if (!slotFile(slot, "state").isFile()) return null;
        try (BufferedReader r = new BufferedReader(new FileReader(slotFile(slot, "txt")))) {
            final String line = r.readLine();
            return line != null && !line.isEmpty() ? line : "saved";
        } catch (java.io.IOException e) {
            return "saved";
        }
    }

    /** The slot's picture: the screen the player is looking at (the file has both, top then bottom). */
    private Bitmap slotPicture(int slot) {
        final Bitmap both = BitmapFactory.decodeFile(slotFile(slot, "png").getAbsolutePath());
        if (both == null || both.getWidth() != 256 || both.getHeight() != 384) return null;
        return Bitmap.createBitmap(both, 0, pad.screen() == NativeInput.SCREEN_TOP ? 0 : 192, 256, 192);
    }

    private int chosenSlot() { return Math.max(1, Math.min(SLOTS, prefs.getInt("slot", 1))); }

    /** The 12 slots (tap one to choose it), then Save and Load for the chosen one. A on a slot: Save or Load it. */
    private void statesTab(LinearLayout list) {
        section(list, "SLOTS");
        final int chosen = chosenSlot();
        final int cardW = (panelW - px(28) - px(6) * (COLUMNS - 1)) / COLUMNS;
        LinearLayout line = null;
        for (int i = 1; i <= SLOTS; i++) {
            if ((i - 1) % COLUMNS == 0) {
                line = new LinearLayout(activity);
                line.setPadding(px(14), 0, px(14), 0);
                list.addView(line);
            }
            final int slot = i;
            final String when = slotTime(slot);
            final boolean sel = slot == chosen;
            final LinearLayout card = new LinearLayout(activity);
            card.setOrientation(LinearLayout.VERTICAL);
            card.setPadding(px(3), px(3), px(3), px(3));
            card.setBackground(sel ? outlined(SELECTION, accent, 8) : outlined(CHIP, EDGE, 8));
            final ImageView pic = new ImageView(activity);
            pic.setScaleType(ImageView.ScaleType.FIT_XY);
            pic.setBackgroundColor(when == null ? ROWS_BG : TAB_BG);
            final Bitmap b = when != null ? slotPicture(slot) : null;
            if (b != null) pic.setImageBitmap(b);
            card.addView(pic, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                    (cardW - px(6)) * 3 / 4));
            final TextView name = text(slot + (when == null ? "  empty" : "  " + when), 11,
                    when == null ? DISABLED : TEXT);
            name.setSingleLine(true);
            name.setEllipsize(TextUtils.TruncateAt.END);
            name.setPadding(px(3), px(3), 0, px(1));
            if (sel) name.setTypeface(Typeface.DEFAULT_BOLD);
            card.addView(name);
            card.setContentDescription("Slot " + slot + ", " + (when == null ? "empty" : "saved " + when)
                    + (sel ? ", chosen" : ""));
            final Item it = new Item("states.slot", card).id(String.valueOf(slot));
            it.grid = slot - 1;
            it.label = "Slot " + slot;
            final int index = items.size();
            items.add(it);
            it.activate = () -> {
                chooseSlot(slot);
                slotDialog(slot);
            };
            card.setOnClickListener(v -> {
                setFocus(index, false);
                chooseSlot(slot);
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(cardW,
                    ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.setMargins((i - 1) % COLUMNS == 0 ? 0 : px(6), px(6), 0, 0);
            line.addView(card, lp);
        }
        final boolean used = slotTime(chosen) != null;
        buttons(list, null, "states.actions", "Slot " + chosen, new String[] {"Save to " + chosen, "Load " + chosen},
                new boolean[] {true, used}, i -> {
                    if (i == 0) save(chosen);
                    else load(chosen);
                }).help("A state is the whole game at that moment. Loading one never changes your save in the game "
                        + "itself.");
    }

    private void chooseSlot(int slot) {
        if (slot == chosenSlot()) return;
        prefs.edit().putInt("slot", slot).apply();
        refresh();
    }

    /** The focused slot (X / Y), else the chosen one. */
    private int focusedSlot() {
        if (focus >= 0 && focus < items.size() && items.get(focus).grid >= 0) return items.get(focus).grid + 1;
        return chosenSlot();
    }

    private void slotDialog(int slot) {
        final String when = slotTime(slot);
        final AlertDialog.Builder b = new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Slot " + slot)
                .setMessage(when == null ? "Empty." : "Saved " + when + ".")
                .setPositiveButton("Save here", (d, w) -> save(slot))
                .setNegativeButton("Cancel", null);
        if (when != null) b.setNeutralButton("Load", (d, w) -> load(slot));
        final AlertDialog d = b.show();
        final View cancel = d.getButton(AlertDialog.BUTTON_NEGATIVE);
        if (cancel != null) cancel.requestFocus();
    }

    private void save(int slot) {
        final String when = slotTime(slot);
        final Runnable go = () -> {
            prefs.edit().putInt("slot", slot).apply();
            NativeInput.nativeSaveState(slot);
            close();  // (back to the game: "Saved to slot N" shows over it)
        };
        if (when == null) go.run();
        else confirm("Save over slot " + slot + "?", "It holds the state saved " + when + ". Saving replaces it.",
                "Save over it", go);
    }

    private void load(int slot) {
        if (slotTime(slot) == null) return;
        prefs.edit().putInt("slot", slot).apply();
        NativeInput.nativeLoadState(slot);
        close();
    }

    // ---- TROPHIES ---------------------------------------------------------------------------------------------------

    private void trophiesTab(LinearLayout list) {
        if (cfg.achievementsHandler == null) {
            section(list, "TROPHIES");
            note(list, "This game has no trophies yet.");
            return;
        }
        final File achFile = new File(gameFilesDir(), "saves/achievements.txt");
        actionRow(list, "trophies.open", null, cfg.achievementsHandler.menuLabel(achFile, true), false,
                () -> cfg.achievementsHandler.show(activity, achFile, true, this::refresh));
    }

    // ---- DEV --------------------------------------------------------------------------------------------------------

    private int devTestIdx = 0;
    private int devSaveIdx = 0;
    private int devWarpCourse = 0;
    private int devWarpMap = 0;

    private void devTab(LinearLayout list) {
        // The dev sandbox: the game starts again on the dev save (a 100% save); the player's save is not written.
        final boolean sandbox = NativeInput.nativeSandbox();
        final boolean sandboxSave = NativeInput.nativeSandboxAvailable();
        final Item box = buttonsRow(list, "dev.sandbox", sandbox ? "Dev sandbox (on)" : null,
                new String[] {sandbox ? "Load 100% again" : "Load 100% dev save", "Back to my save"},
                new boolean[] {sandboxSave, sandbox}, i -> {
                    NativeInput.nativeSetSandbox(i == 0);
                    close();
                });
        if (sandbox) box.help("The game is on the dev save. Your own save is not touched.");
        else if (!sandboxSave) box.help("No dev save: put one in the data folder as dev/base.sav.");

        // The story saves (dev/saves/, imported by the PC launcher's Settings > Advanced > Dev saves).
        final String[] saves = NativeInput.nativeSandboxSaves();
        if (saves != null && saves.length > 0) {
            if (devSaveIdx >= saves.length) devSaveIdx = 0;
            stepperRow(list, "dev.sandbox_saves", "Story saves (" + (devSaveIdx + 1) + "/" + saves.length + ")",
                    saves[devSaveIdx], saves.length > 1,
                    d -> devSaveIdx = (devSaveIdx + d + saves.length) % saves.length, () -> {
                        NativeInput.nativeLoadSandboxSave(devSaveIdx);
                        close();
                    });
        }
        // Dev states: a save state of this moment kept apart from the player's slots, and the newest one back.
        final int devStates = NativeInput.nativeDevStates();
        buttonsRow(list, "dev.states", null, new String[] {"Quick save", "Quick load"}, new boolean[] {true, devStates > 0},
                i -> {
                    NativeInput.nativeDevQuickState(i == 1);
                    close();
                }).help(devStates > 0 ? devStates + " kept in dev_states/ (the newest quick saves stay)."
                                      : "None yet. A quick save keeps this moment, apart from your slots.");

        final String[] states = NativeInput.nativeTestStates();
        if (states != null && states.length > 0) {
            if (devTestIdx >= states.length) devTestIdx = 0;
            stepperRow(list, "dev.jump", null, states[devTestIdx] + " (" + (devTestIdx + 1) + "/" + states.length + ")",
                    states.length > 1, d -> devTestIdx = (devTestIdx + d + states.length) % states.length, () -> {
                        NativeInput.nativeLoadTestState(states[devTestIdx]);
                        close();
                    });
        }
        toggleRow(list, "dev.overlay", null, NativeInput.nativeDebugOverlay(), NativeInput::nativeSetDebugOverlay);
        choiceRow(list, "dev.speed", null, new String[] {"1x", "2x", "4x", "Max"}, NativeInput.nativeDebugSpeed(), null,
                NativeInput::nativeSetDebugSpeed);
        final boolean held = NativeInput.nativeDebugHold();
        toggleRow(list, "dev.hold", null, held, NativeInput::nativeSetDebugHold);
        if (held) actionRow(list, "dev.step", "Frame step (+1 frame)", null, false, NativeInput::nativeDebugStep);
        buttonsRow(list, "dev.actions", null, new String[] {"Debug save", "Debug load"}, null, i -> {
            if (i == 0) {
                NativeInput.nativeDebugSave();
                close();
            } else {
                confirm("Debug load", "Go back to the debug state? This moment is lost unless it is saved.", "Load",
                        () -> {
                            NativeInput.nativeDebugLoad();
                            close();
                        });
            }
        });

        final String[] courses = NativeInput.nativeWarpCourses();
        if (courses != null && courses.length > 0) {
            if (devWarpCourse >= courses.length) devWarpCourse = 0;
            final String where = NativeInput.nativeWarpWhere();
            final String armed = NativeInput.nativeWarpArmed();
            final boolean isArmed = armed != null && !armed.isEmpty();
            stepperRow(list, "dev.warp", "Warp to (at the next exit)" + (isArmed ? ": " + armed : ""),
                    devWarpCourse + ": " + courses[devWarpCourse], courses.length > 1,
                    d -> devWarpCourse = (devWarpCourse + d + courses.length) % courses.length, () -> {
                        if (isArmed) {
                            NativeInput.nativeWarpCancel();
                            refresh();
                        } else {
                            NativeInput.nativeWarpArm(devWarpCourse, devWarpMap << 8);
                            close();
                        }
                    }).help((where != null && !where.isEmpty() ? "Now: " + where + ". " : "")
                            + (isArmed ? "A cancels the armed warp." : "Left and Right pick a place; A arms the warp, "
                            + "taken at the next exit."));
            buttonsRow(list, "dev.warp_place", "Warp: map " + devWarpMap, new String[] {"Map -", "Map +"},
                    new boolean[] {devWarpMap > 0, devWarpMap < 255}, i -> {
                        devWarpMap = Math.max(0, Math.min(255, devWarpMap + (i == 0 ? -1 : 1)));
                        refresh();
                    });
        }
    }

    // ---- INFO -------------------------------------------------------------------------------------------------------

    private void infoTab(LinearLayout list) {
        final String version = cfg.versionName + (cfg.commit != null && !cfg.commit.isEmpty() ? " (" + cfg.commit + ")"
                                                                                               : "");
        infoRow(list, "info.build", null, version);
        final boolean eur = LauncherLook.isEuropeRom(gameFilesDir(), cfg.romRelPath, cfg.europeGameCode);
        final String game = cfg.title.substring(cfg.title.lastIndexOf('\n') + 1);
        infoRow(list, "info.rom", null, game + (eur ? " (Europe)" : ""));
        infoRow(list, "info.fps", null, fps());
        infoRow(list, "info.buttons", null, "Select + Start, or ≡ on the touch controls: this menu. L3: the other "
                + "screen. Back: asks before the game closes.");
        infoRow(list, "info.menu", null, "L and R: tabs. Up and Down: rows. Left and Right: a row's value. A: choose. "
                + "B: back. Start: close.");
        toggleRow(list, "info.unpaced", null, NativeInput.unpacedOn, on -> {
            NativeInput.unpacedOn = on;
            NativeInput.nativeSetUnpaced(on);
        });
        toggleRow(list, "info.dev", null, prefs.getBoolean("dev", false),
                on -> prefs.edit().putBoolean("dev", on).apply());
        note(list, "The game's own code runs natively (recompiled for this phone); melonDS provides the DS hardware. "
                + "Touch the picture: it is the stylus.");
    }

    // ---- a controller -----------------------------------------------------------------------------------------------

    /** A controller's key while the menu is open: always the menu's (true). Start and Select are the activity's. */
    boolean onControllerKey(KeyEvent e) {
        if (root == null) return false;
        final boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        final boolean first = down && e.getRepeatCount() == 0;
        switch (e.getKeyCode()) {
            case KeyEvent.KEYCODE_DPAD_UP:
                if (down) move(0, -1);
                return true;
            case KeyEvent.KEYCODE_DPAD_DOWN:
                if (down) move(0, +1);
                return true;
            case KeyEvent.KEYCODE_DPAD_LEFT:
                if (down) move(-1, 0);
                return true;
            case KeyEvent.KEYCODE_DPAD_RIGHT:
                if (down) move(+1, 0);
                return true;
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_DPAD_CENTER: case KeyEvent.KEYCODE_ENTER:
                if (!down && e.getRepeatCount() == 0) activate();
                return true;
            case KeyEvent.KEYCODE_BUTTON_B: case KeyEvent.KEYCODE_BACK:
                if (!down) back();
                return true;
            case KeyEvent.KEYCODE_BUTTON_L1:
                if (first) switchTab(-1);
                return true;
            case KeyEvent.KEYCODE_BUTTON_R1:
                if (first) switchTab(+1);
                return true;
            case KeyEvent.KEYCODE_BUTTON_X:
                if (first && tab == MenuRows.STATES) save(focusedSlot());
                return true;
            case KeyEvent.KEYCODE_BUTTON_Y:
                if (first && tab == MenuRows.STATES) load(focusedSlot());
                return true;
            default:
                return true;
        }
    }

    private int heldDx, heldDy;  // the stick's or hat's direction held (repeats while held, as on PC)

    private final Runnable repeat = new Runnable() {
        @Override public void run() {
            if (root == null || (heldDx == 0 && heldDy == 0)) return;
            move(heldDx, heldDy);
            handler.postDelayed(this, REPEAT_NEXT_MS);
        }
    };

    /** The stick or the D-pad's hat while the menu is open: a direction (-1, 0, +1 each way), 0, 0 when let go. */
    void onControllerMove(int dx, int dy) {
        if (root == null) return;
        handler.removeCallbacks(repeat);
        heldDx = dx;
        heldDy = dy;
        if (dx == 0 && dy == 0) return;
        move(dx, dy);
        handler.postDelayed(repeat, REPEAT_FIRST_MS);
    }

    private int gridIndex(int cell) {
        for (int i = 0; i < items.size(); i++)
            if (items.get(i).grid == cell) return i;
        return -1;
    }

    private void move(int dx, int dy) {
        if (items.isEmpty()) return;
        if (focus < 0) {
            setFocus(firstFocusable(), true);
            return;
        }
        final Item it = items.get(focus);
        if (dy != 0) {
            if (it.grid >= 0) {  // a save slot: a line of the grid up or down
                final int to = it.grid + dy * COLUMNS;
                if (to < 0) return;
                if (to < SLOTS) {
                    setFocus(gridIndex(to), true);
                    return;
                }
                final int after = nextFocusable(gridIndex(SLOTS - 1), +1);
                if (after >= 0) setFocus(after, true);
                return;
            }
            final int next = nextFocusable(focus, dy);
            if (next >= 0) setFocus(next, true);
        } else if (dx != 0) {
            if (it.grid >= 0) {  // a save slot: the next one in its line
                final int to = it.grid + dx;
                if (to >= 0 && to < SLOTS && to / COLUMNS == it.grid / COLUMNS) setFocus(gridIndex(to), true);
                return;
            }
            if (it.enabled && it.step != null) it.step.accept(dx);
        }
    }

    private void activate() {
        if (focus < 0 || focus >= items.size()) {
            setFocus(firstFocusable(), true);
            return;
        }
        final Item it = items.get(focus);
        if (it.enabled && it.activate != null) it.activate.run();
    }

    // ---- widgets ----------------------------------------------------------------------------------------------------

    private int px(float v) { return (int) (v * dp + 0.5f); }

    private TextView text(String s, float sp, int color) {
        final TextView t = new TextView(activity);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        return t;
    }

    private GradientDrawable rounded(int color, float radiusDp) {
        final GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        bg.setCornerRadius(px(radiusDp));
        return bg;
    }

    private GradientDrawable outlined(int color, int stroke, float radiusDp) {
        final GradientDrawable bg = rounded(color, radiusDp);
        bg.setStroke(Math.max(1, px(1)), stroke);
        return bg;
    }

    private GradientDrawable roundedTop(int color, float radiusDp) {
        final GradientDrawable bg = new GradientDrawable();
        bg.setColor(color);
        final float r = px(radiusDp);
        bg.setCornerRadii(new float[] {r, r, r, r, 0, 0, 0, 0});
        return bg;
    }
}
