package com.ntrrecomp.engine;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;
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

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/**
 * Redesigned Phantom Tracks Android launcher UI: midnight slate + dynamic per-game accents,
 * adaptive landscape sidebar rail / portrait bottom nav, Hero view, unified Settings with
 * "Game < All games | PH | ST >" scope stepper, Advanced dev tools / test states, and 2-card About view.
 */
final class LauncherLook {
    static final int REQUEST_BACKGROUND = 41;
    private static final String BG_FILE = "launcher_bg.img";

    static final int BG = 0xFF0B0F17;
    static final int RAIL = 0xFF0E131D;
    static final int CARD = 0xFF131A27;
    static final int CARD_HOVER = 0xFF1A2334;
    static final int BORDER = 0xFF222E42;
    static final int TEXT = 0xFFF1F5F9;
    static final int MUTED = 0xFF94A3B8;
    static final int DIM = 0xFF475569;
    static final int INK = 0xFF0B0F17;
    static final int GOOD = 0xFF34D399;
    static final int WARN = 0xFFFBBF24;
    static final int ACCENT_ALL = 0xFF38BDF8;

    static final int PAGE_HERO = 0, PAGE_SETTINGS = 1, PAGE_ABOUT = 2, PAGE_CONTROLLER_MAP = 3;
    static final String[] CAT_NAMES = {"Display", "Graphics", "Controls", "Game", "Launcher", "Games", "Advanced"};

    interface Host {
        void onSelectGame(GameConfig g);
        void onContinue();
        void onStartGame();
        void onBuildGame();
        void onPickRom();
        void onPickModule();
        void onSaveFile();
        void onGameRom();
        void onMigrate();
        void onUninstall();
        void onMoveFromStandalone();
        void onExportSuiteBundle();
        void onAchievements();
        void onInstallUpdate();
        void onReportBug();
        void onOpenGitHub();
        void onViewLog();
        void onImportTestState();
        void onImportSavePack();
        void onLaunchTestState(File stateFile);
        void onRefresh();
    }

    static final class HeroState {
        boolean hasRom;
        boolean hasModule;
        boolean hasResume;
        String resumeTime;
        String romSummary;
        int foreignMigrateCount;
        String updateAvailable;
        boolean showMoveFromStandalone;
        boolean showMoveToSuite;
        List<File> testStates = new ArrayList<>();
    }

    private final Activity a;
    private final GameRegistry registry;
    private GameConfig cfg;
    final FrameLayout root;
    int page = PAGE_HERO;
    int settingsCategory = 0;
    int settingsScope = 0;  // 0 = All games (shared), 1..N = games[i-1]
    private int settingsScrollY = 0;
    private int catScrollX = 0;
    private int selectedDsBtn = -1;
    private Host activeHost;

    LauncherLook(Activity a, GameConfig cfg) {
        this.a = a;
        this.registry = GameRegistry.of(a);
        this.cfg = cfg;
        this.root = new FrameLayout(a);
        this.root.setBackgroundColor(BG);
    }

    void setGameConfig(GameConfig cfg) { this.cfg = cfg; }

    private File filesDir() { return GameRegistry.filesDir(a, cfg); }

    int dp(float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, a.getResources().getDisplayMetrics()));
    }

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

    boolean onKey(KeyEvent e) {
        if (page == PAGE_CONTROLLER_MAP) {
            if (e.getKeyCode() == KeyEvent.KEYCODE_BACK) {
                if (e.getAction() == KeyEvent.ACTION_UP) handleBack();
                return true;
            }
            if (selectedDsBtn >= 0 && e.getAction() == KeyEvent.ACTION_DOWN) {
                final String padBtn = PadMap.fromKeyCode(e.getKeyCode());
                if (padBtn != null) {
                    final SharedPreferences sp = ScopedPrefs.prefsForScope(a, registry, settingsScope);
                    final PadMap pm = PadMap.parse(sp.getString(PadMap.PREF, null));
                    pm.bind(selectedDsBtn, padBtn);
                    ScopedPrefs.putEveryGame(a, registry, PadMap.PREF, pm.toString());
                    selectedDsBtn = -1;
                    if (activeHost != null) activeHost.onRefresh();
                    return true;
                }
            }
        }
        if (e.getKeyCode() != KeyEvent.KEYCODE_BUTTON_A) return false;
        View f = a.getCurrentFocus();
        if (f != null && e.getAction() == KeyEvent.ACTION_UP) f.performClick();
        return true;
    }

    boolean handleBack() {
        if (page != PAGE_CONTROLLER_MAP) return false;
        if (selectedDsBtn >= 0) {
            selectedDsBtn = -1;
        } else {
            page = PAGE_SETTINGS;
            settingsCategory = 2;
        }
        if (activeHost != null) activeHost.onRefresh();
        return true;
    }

    private boolean isLandscape() {
        android.util.DisplayMetrics m = a.getResources().getDisplayMetrics();
        return m.widthPixels > m.heightPixels;
    }

    private int activeAccent() {
        if ((page == PAGE_SETTINGS || page == PAGE_CONTROLLER_MAP) && registry.isSuite() && settingsCategory <= 3) {
            if (settingsScope == 0) return ACCENT_ALL;
            return registry.games().get(Math.max(0, Math.min(registry.games().size() - 1, settingsScope - 1))).accentColor;
        }
        return cfg.accentColor;
    }

    void render(HeroState hs, Host host) {
        this.activeHost = host;
        root.removeAllViews();
        final int accent = activeAccent();
        final boolean landscape = isLandscape();

        final LinearLayout shell = new LinearLayout(a);
        shell.setOrientation(landscape ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        shell.setBackgroundColor(BG);

        if (landscape) {
            shell.addView(buildSidebar(accent, host), new LinearLayout.LayoutParams(dp(206), -1));
            final FrameLayout content = new FrameLayout(a);
            content.addView(buildMainPane(hs, accent, host, true), new FrameLayout.LayoutParams(-1, -1));
            shell.addView(content, new LinearLayout.LayoutParams(0, -1, 1));
        } else {
            shell.addView(buildPortraitTopBar(accent, host), new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));
            final FrameLayout content = new FrameLayout(a);
            content.addView(buildMainPane(hs, accent, host, false), new FrameLayout.LayoutParams(-1, -1));
            shell.addView(content, new LinearLayout.LayoutParams(-1, 0, 1));
            shell.addView(buildPortraitBottomNav(accent, host), new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));
        }

        root.addView(shell, new FrameLayout.LayoutParams(-1, -1));
    }

    // ---- Navigation Chrome ------------------------------------------------------------------------------------------

    private View buildSidebar(int accent, Host host) {
        final LinearLayout rail = new LinearLayout(a);
        rail.setOrientation(LinearLayout.VERTICAL);
        rail.setBackgroundColor(RAIL);
        rail.setPadding(dp(12), dp(14), dp(12), dp(12));

        final TextView brand = text("Phantom Tracks", 15, TEXT, true);
        brand.setPadding(dp(6), dp(2), dp(6), dp(12));
        rail.addView(brand);

        if (registry.isSuite()) {
            final TextView hdr = text("GAMES", 10, DIM, true);
            hdr.setPadding(dp(6), dp(4), dp(6), dp(6));
            rail.addView(hdr);
            for (GameConfig g : registry.games()) {
                final File gf = GameRegistry.filesDir(a, g);
                final boolean hasRom = new File(gf, g.romRelPath).isFile();
                final boolean hasMod = !g.shell || new File(gf, "game/" + g.moduleLibName).isFile();
                final boolean active = (page == PAGE_HERO && g == cfg);
                final String status = (hasRom && hasMod) ? "Ready" : hasRom ? "Needs build" : "ROM required";
                final int dotColor = (hasRom && hasMod) ? GOOD : hasRom ? WARN : DIM;
                rail.addView(navItem(g.shortTitle, status, active, g.accentColor, dotColor, () -> {
                    page = PAGE_HERO;
                    host.onSelectGame(g);
                }));
            }
        } else {
            rail.addView(navItem(cfg.shortTitle, null, page == PAGE_HERO, cfg.accentColor, 0, () -> {
                page = PAGE_HERO;
                host.onRefresh();
            }));
        }

        final View spacer = new View(a);
        rail.addView(spacer, new LinearLayout.LayoutParams(-1, 0, 1));

        rail.addView(navItem("Settings", null, page == PAGE_SETTINGS || page == PAGE_CONTROLLER_MAP, accent, 0, () -> {
            selectedDsBtn = -1;
            page = PAGE_SETTINGS;
            host.onRefresh();
        }));
        rail.addView(navItem("About", null, page == PAGE_ABOUT, accent, 0, () -> {
            page = PAGE_ABOUT;
            host.onRefresh();
        }));

        final LinearLayout foot = new LinearLayout(a);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        foot.setPadding(0, dp(8), 0, 0);
        foot.addView(footerLink("GitHub", host::onOpenGitHub), new LinearLayout.LayoutParams(0, -2, 1));
        foot.addView(footerLink("Report Bug", host::onReportBug), new LinearLayout.LayoutParams(0, -2, 1));
        rail.addView(foot);
        return rail;
    }

    private View buildPortraitTopBar(int accent, Host host) {
        final LinearLayout bar = new LinearLayout(a);
        bar.setOrientation(LinearLayout.VERTICAL);
        bar.setBackgroundColor(RAIL);
        bar.setPadding(dp(14), dp(12), dp(14), dp(8));

        final TextView brand = text("Phantom Tracks", 16, TEXT, true);
        bar.addView(brand);

        if (registry.isSuite()) {
            final LinearLayout pills = new LinearLayout(a);
            pills.setOrientation(LinearLayout.HORIZONTAL);
            pills.setPadding(0, dp(8), 0, 0);
            for (GameConfig g : registry.games()) {
                final boolean sel = (g == cfg && page == PAGE_HERO);
                final TextView p = chipView(g.shortTitle, sel, g.accentColor, () -> {
                    page = PAGE_HERO;
                    host.onSelectGame(g);
                });
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(34), 1);
                lp.setMargins(0, 0, dp(6), 0);
                pills.addView(p, lp);
            }
            bar.addView(pills);
        }
        return bar;
    }

    private View buildPortraitBottomNav(int accent, Host host) {
        final LinearLayout nav = new LinearLayout(a);
        nav.setOrientation(LinearLayout.HORIZONTAL);
        nav.setBackgroundColor(RAIL);
        nav.setPadding(dp(8), dp(6), dp(8), dp(8));

        final String[] labels = {"Games", "Settings", "About"};
        for (int i = 0; i < 3; i++) {
            final int pIdx = i;
            final boolean sel = (page == pIdx) || (pIdx == PAGE_SETTINGS && page == PAGE_CONTROLLER_MAP);
            final TextView btn = chipView(labels[i], sel, accent, () -> {
                selectedDsBtn = -1;
                page = pIdx;
                host.onRefresh();
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(38), 1);
            lp.setMargins(dp(4), 0, dp(4), 0);
            nav.addView(btn, lp);
        }
        return nav;
    }

    private View navItem(String title, String sub, boolean active, int accent, int dotColor, Runnable onClick) {
        final LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setFocusable(true);
        row.setClickable(true);
        row.setPadding(dp(8), dp(8), dp(10), dp(8));
        row.setBackground(pillDrawable(active ? CARD : Color.TRANSPARENT, active ? BORDER : Color.TRANSPARENT, 8));
        final LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(-1, -2);
        rlp.setMargins(0, 0, 0, dp(4));
        row.setLayoutParams(rlp);

        final View bar = new View(a);
        bar.setBackgroundColor(active ? accent : Color.TRANSPARENT);
        row.addView(bar, new LinearLayout.LayoutParams(dp(3), dp(24)));

        final LinearLayout col = new LinearLayout(a);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setPadding(dp(8), 0, dp(4), 0);
        col.addView(text(title, 13, active ? TEXT : MUTED, active));
        if (sub != null) {
            final TextView s = text(sub, 10, dotColor != 0 ? dotColor : DIM, false);
            col.addView(s);
        }
        row.addView(col, new LinearLayout.LayoutParams(0, -2, 1));
        row.setOnClickListener(v -> onClick.run());
        return row;
    }

    private View footerLink(String label, Runnable onClick) {
        final TextView t = text(label, 11, MUTED, false);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(4), dp(8), dp(4), dp(8));
        t.setFocusable(true);
        t.setClickable(true);
        t.setOnClickListener(v -> onClick.run());
        return t;
    }

    // ---- Main Pane Router -------------------------------------------------------------------------------------------

    private View buildMainPane(HeroState hs, int accent, Host host, boolean landscape) {
        if (page == PAGE_HERO) return buildHero(hs, accent, host, landscape);
        if (page == PAGE_SETTINGS) return buildSettings(hs, accent, host, landscape);
        if (page == PAGE_CONTROLLER_MAP) return buildControllerMap(accent, host, landscape);
        return buildAbout(accent, host, landscape);
    }

    // ---- Hero View --------------------------------------------------------------------------------------------------

    private View buildHero(HeroState hs, int accent, Host host, boolean landscape) {
        final FrameLayout hero = new FrameLayout(a);
        final GradientDrawable bgGrad = new GradientDrawable(
                GradientDrawable.Orientation.TOP_BOTTOM,
                new int[] {blendAlpha(accent, BG, 0x26), BG, BG});
        hero.setBackground(bgGrad);

        final ScrollView scroll = new ScrollView(a);
        final LinearLayout body = new LinearLayout(a);
        body.setOrientation(LinearLayout.VERTICAL);
        body.setPadding(dp(22), dp(18), dp(22), dp(20));

        if (hs.updateAvailable != null) {
            final TextView upd = chipView("Update " + hs.updateAvailable + " available — Tap to install", true, accent,
                    host::onInstallUpdate);
            upd.setPadding(dp(12), dp(8), dp(12), dp(8));
            final LinearLayout.LayoutParams ulp = new LinearLayout.LayoutParams(-2, -2);
            ulp.gravity = Gravity.END;
            ulp.setMargins(0, 0, 0, dp(10));
            body.addView(upd, ulp);
        }

        // Cover art
        final Bitmap cover = loadCoverOrBackground();
        if (cover != null) {
            final ImageView iv = new ImageView(a);
            iv.setImageBitmap(cover);
            iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
            final LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(-1, dp(landscape ? 210 : 220));
            ilp.setMargins(0, dp(4), 0, dp(14));
            body.addView(iv, ilp);
        }

        // Status pill
        final String statusTxt = (hs.hasRom && hs.hasModule) ? "Ready"
                : hs.hasRom ? "Needs build" : "ROM required";
        final int statusCol = (hs.hasRom && hs.hasModule) ? GOOD : hs.hasRom ? WARN : MUTED;
        final TextView pill = text("  \u2022  " + statusTxt + "  ", 11, statusCol, true);
        pill.setPadding(dp(8), dp(4), dp(8), dp(4));
        pill.setBackground(pillDrawable(CARD, BORDER, 12));
        final LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(-2, -2);
        plp.setMargins(0, 0, 0, dp(8));
        body.addView(pill, plp);

        body.addView(text(cfg.shortTitle, 24, TEXT, true));
        if (cfg.subtitle != null && !cfg.subtitle.isEmpty()) {
            final TextView sub = text(cfg.subtitle, 13, MUTED, false);
            sub.setPadding(0, dp(4), 0, dp(10));
            body.addView(sub);
        }
        final String foot = hs.hasResume ? ("Last played " + hs.resumeTime)
                : (hs.romSummary != null ? hs.romSummary : "Choose your own .nds ROM to get started.");
        final TextView footTv = text(foot, 11.5f, DIM, false);
        footTv.setPadding(0, 0, 0, dp(16));
        body.addView(footTv);

        // Action buttons
        final LinearLayout actions = new LinearLayout(a);
        actions.setOrientation(landscape ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);

        if (!hs.hasRom) {
            addCta(actions, "Choose ROM (.nds)\u2026", true, accent, landscape, host::onPickRom);
            if (hs.showMoveFromStandalone) {
                addCta(actions, "Move from standalone", false, accent, landscape, host::onMoveFromStandalone);
            }
        } else if (cfg.shell && !hs.hasModule) {
            addCta(actions, "Build the game", true, accent, landscape, host::onBuildGame);
            addCta(actions, "Use PC module\u2026", false, accent, landscape, host::onPickModule);
        } else if (hs.hasResume) {
            addCta(actions, "Continue", true, accent, landscape, host::onContinue);
            addCta(actions, "New / Start", false, accent, landscape, host::onStartGame);
        } else {
            addCta(actions, "Play", true, accent, landscape, host::onStartGame);
            addCta(actions, "Change ROM", false, accent, landscape, host::onGameRom);
        }
        body.addView(actions);

        if (hs.foreignMigrateCount > 0) {
            final TextView mig = chipView("Migrate " + hs.foreignMigrateCount + " state(s) from another ROM", false,
                    accent, host::onMigrate);
            final LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(-1, dp(40));
            mlp.setMargins(0, dp(10), 0, 0);
            body.addView(mig, mlp);
        }

        scroll.addView(body);
        hero.addView(scroll, new FrameLayout.LayoutParams(-1, -1));
        return hero;
    }

    private void addCta(LinearLayout parent, String label, boolean primary, int accent, boolean landscape, Runnable onClick) {
        final TextView btn = text(label, 14, primary ? INK : TEXT, true);
        btn.setGravity(Gravity.CENTER);
        btn.setPadding(dp(18), dp(12), dp(18), dp(12));
        btn.setBackground(pillDrawable(primary ? accent : CARD, primary ? accent : BORDER, 10));
        btn.setFocusable(true);
        btn.setClickable(true);
        btn.setOnClickListener(v -> onClick.run());
        final LinearLayout.LayoutParams lp = landscape
                ? new LinearLayout.LayoutParams(0, dp(46), 1)
                : new LinearLayout.LayoutParams(-1, dp(46));
        lp.setMargins(0, 0, landscape ? dp(10) : 0, landscape ? 0 : dp(8));
        parent.addView(btn, lp);
    }

    // ---- Unified Settings View --------------------------------------------------------------------------------------

    private View buildSettings(HeroState hs, int accent, Host host, boolean landscape) {
        final LinearLayout wrap = new LinearLayout(a);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setPadding(dp(18), dp(14), dp(18), dp(12));

        wrap.addView(text("Settings", 20, TEXT, true));
        final String scopeName = scopeLabel();
        final TextView sub = text("Applies to " + scopeName + ". Changes save automatically.", 12, MUTED, false);
        sub.setPadding(0, dp(2), 0, dp(10));
        wrap.addView(sub);

        // Category selector row
        final android.widget.HorizontalScrollView catScroll = new android.widget.HorizontalScrollView(a);
        catScroll.setHorizontalScrollBarEnabled(false);
        final LinearLayout catRow = new LinearLayout(a);
        catRow.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < CAT_NAMES.length; i++) {
            final int ci = i;
            final TextView chip = chipView(CAT_NAMES[i], settingsCategory == ci, accent, () -> {
                if (settingsCategory != ci) settingsScrollY = 0;
                settingsCategory = ci;
                host.onRefresh();
            });
            final LinearLayout.LayoutParams clp = new LinearLayout.LayoutParams(-2, dp(34));
            clp.setMargins(0, 0, dp(6), 0);
            catRow.addView(chip, clp);
        }
        catScroll.addView(catRow);
        if (catScrollX > 0) {
            final int targetX = catScrollX;
            catScroll.getViewTreeObserver().addOnPreDrawListener(new android.view.ViewTreeObserver.OnPreDrawListener() {
                @Override public boolean onPreDraw() {
                    catScroll.getViewTreeObserver().removeOnPreDrawListener(this);
                    catScroll.scrollTo(targetX, 0);
                    catScroll.getViewTreeObserver().addOnScrollChangedListener(() -> catScrollX = catScroll.getScrollX());
                    return true;
                }
            });
        } else {
            catScroll.getViewTreeObserver().addOnScrollChangedListener(() -> catScrollX = catScroll.getScrollX());
        }
        wrap.addView(catScroll, new LinearLayout.LayoutParams(-1, -2));

        // Rounded settings card
        final LinearLayout card = new LinearLayout(a);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(pillDrawable(CARD, BORDER, 12));
        card.setPadding(dp(14), dp(12), dp(14), dp(10));
        final LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(-1, 0, 1);
        cardLp.setMargins(0, dp(10), 0, 0);

        final ScrollView sv = new ScrollView(a);
        final LinearLayout rows = new LinearLayout(a);
        rows.setOrientation(LinearLayout.VERTICAL);

        final SharedPreferences sp = ScopedPrefs.prefsForScope(a, registry, settingsScope);
        final SharedPreferences gamePrefs = a.getSharedPreferences(cfg.prefsName, Context.MODE_PRIVATE);

        if (registry.isSuite() && settingsCategory <= 3) {
            final int count = registry.games().size() + 1;
            stepperRow(rows, "Game", scopeName, accent, () -> {
                settingsScope = (settingsScope + count - 1) % count;
                host.onRefresh();
            }, () -> {
                settingsScope = (settingsScope + 1) % count;
                host.onRefresh();
            });
        }

        if (settingsCategory == 0) { // Display
            final String[] scr = {"Touch", "Top", "Both"};
            final int sIdx = Math.max(0, Math.min(2, sp.getInt("screen", 0)));
            stepperRow(rows, "Screen layout", scr[sIdx], accent, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "screen", (sIdx + 2) % 3);
                host.onRefresh();
            }, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "screen", (sIdx + 1) % 3);
                host.onRefresh();
            });
            toggleRow(rows, "Portrait (stacked screens)", sp.getBoolean("portrait", false), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "portrait", v);
                host.onRefresh();
            });
            toggleRow(rows, "FPS counter", sp.getBoolean("fps", false), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "fps", v);
                host.onRefresh();
            });
            toggleRow(rows, "Subtitles on touch screen", sp.getBoolean("subtitles", false), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "subtitles", v);
                host.onRefresh();
            });
            toggleRow(rows, "HD dialogue text", sp.getBoolean("hd_text", false), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "hd_text", v);
                host.onRefresh();
            });
        } else if (settingsCategory == 1) { // Graphics
            final boolean gpu = sp.getBoolean("gpu", cfg.gpuDefault);
            final boolean compute = sp.getBoolean("compute", true);
            final int ren = !gpu ? 0 : compute ? 2 : 1;
            final String[] rens = {"Software", "OpenGL", "Compute"};
            stepperRow(rows, "Renderer", rens[ren], accent, () -> {
                final int nr = (ren + 2) % 3;
                ScopedPrefs.putBoolean(a, registry, settingsScope, "gpu", nr > 0);
                ScopedPrefs.putBoolean(a, registry, settingsScope, "compute", nr == 2);
                host.onRefresh();
            }, () -> {
                final int nr = (ren + 1) % 3;
                ScopedPrefs.putBoolean(a, registry, settingsScope, "gpu", nr > 0);
                ScopedPrefs.putBoolean(a, registry, settingsScope, "compute", nr == 2);
                host.onRefresh();
            });
            final int sc = sp.getInt("scale", 2) >= 4 ? 4 : 2;
            stepperRow(rows, "Resolution", gpu ? (sc + "\u00d7") : "1\u00d7 (SW)", accent, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "scale", sc == 4 ? 2 : 4);
                host.onRefresh();
            }, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "scale", sc == 4 ? 2 : 4);
                host.onRefresh();
            });
            final int tex = Math.max(0, Math.min(3, sp.getInt("textures", 0)));
            final String[] texs = {"Pixels", "Smooth", "Sharp", "xBR"};
            stepperRow(rows, "3D textures (OpenGL)", texs[tex], accent, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "textures", (tex + 3) % 4);
                host.onRefresh();
            }, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "textures", (tex + 1) % 4);
                host.onRefresh();
            });
            toggleRow(rows, "Smooth picture filter", sp.getBoolean("smooth", false), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "smooth", v);
                host.onRefresh();
            });
            final int fixes = Math.max(0, Math.min(3, sp.getInt("fixes", 0)));
            final String[] fixNames = {"Off", "Seams", "Warp", "Both"};
            stepperRow(rows, "3D fixes", fixNames[fixes], accent, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "fixes", (fixes + 3) % 4);
                host.onRefresh();
            }, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "fixes", (fixes + 1) % 4);
                host.onRefresh();
            });
            final int[] wideModes = {0, 3, 1, 2};
            final String[] wideNames = {"4:3", "16:10", "16:9", "21:9"};
            final int curWm = sp.getBoolean("wide", false) ? Math.max(1, Math.min(3, sp.getInt("wide_mode", 1))) : 0;
            int wi = 0;
            for (int k = 0; k < wideModes.length; k++) if (wideModes[k] == curWm) wi = k;
            final int wideIdx = wi;
            stepperRow(rows, "Widescreen", wideNames[wideIdx], accent, () -> {
                final int nw = wideModes[(wideIdx + 3) % 4];
                ScopedPrefs.putBoolean(a, registry, settingsScope, "wide", nw != 0);
                if (nw != 0) ScopedPrefs.putInt(a, registry, settingsScope, "wide_mode", nw);
                host.onRefresh();
            }, () -> {
                final int nw = wideModes[(wideIdx + 1) % 4];
                ScopedPrefs.putBoolean(a, registry, settingsScope, "wide", nw != 0);
                if (nw != 0) ScopedPrefs.putInt(a, registry, settingsScope, "wide_mode", nw);
                host.onRefresh();
            });
            toggleRow(rows, "3D at 60 fps (test)", sp.getBoolean("interpolate", false), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "interpolate", v);
                host.onRefresh();
            });
        } else if (settingsCategory == 2) { // Controls
            final int pm = Math.max(0, Math.min(2, sp.getInt("pad_mode", 0)));
            final String[] pms = {"Auto", "Controller", "Touch"};
            stepperRow(rows, "Input mode", pms[pm], accent, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "pad_mode", (pm + 2) % 3);
                host.onRefresh();
            }, () -> {
                ScopedPrefs.putInt(a, registry, settingsScope, "pad_mode", (pm + 1) % 3);
                host.onRefresh();
            });
            toggleRow(rows, "Button actions", sp.getBoolean("pad_play", true), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "pad_play", v);
                host.onRefresh();
            });
            toggleRow(rows, "Analog stick movement", sp.getBoolean("stick_mode", false), accent, v -> {
                ScopedPrefs.putBoolean(a, registry, settingsScope, "stick_mode", v);
                host.onRefresh();
            });
            final PadMap pmCur = PadMap.parse(sp.getString(PadMap.PREF, null));
            final String[] layoutNames = {"Nintendo layout", "Xbox layout", "Custom layout"};
            actionRow(rows, "Controller button mapping", layoutNames[pmCur.layout()], "Configure", accent, () -> {
                page = PAGE_CONTROLLER_MAP;
                selectedDsBtn = -1;
                host.onRefresh();
            });
        } else if (settingsCategory == 3) { // Game
            final boolean eur = isEuropeRom(filesDir(), cfg.romRelPath, cfg.europeGameCode);
            final String[] langValues = eur ? EUR_LANG_VALUES : USA_LANG_VALUES;
            final String[] langLabels = eur ? EUR_LANG_LABELS : USA_LANG_LABELS;
            final int li = langIndex(langValues, sp.getString("language", "auto"));
            stepperRow(rows, "Firmware language", langLabels[li], accent, () -> {
                ScopedPrefs.putString(a, registry, settingsScope, "language", langValues[(li + langValues.length - 1) % langValues.length]);
                host.onRefresh();
            }, () -> {
                ScopedPrefs.putString(a, registry, settingsScope, "language", langValues[(li + 1) % langValues.length]);
                host.onRefresh();
            });
            if (cfg.achievementsHandler != null) {
                final File achFile = new File(filesDir(), "saves/achievements.txt");
                actionRow(rows, "Achievements", cfg.achievementsHandler.menuLabel(achFile, false), "View", accent,
                        host::onAchievements);
            }
        } else if (settingsCategory == 4) { // Launcher
            if (UpdateCheck.supported(cfg)) {
                toggleRow(rows, "Check GitHub for updates", UpdateCheck.enabled(cfg, gamePrefs), accent, v -> {
                    gamePrefs.edit().putBoolean(UpdateCheck.PREF_ON, v).apply();
                    host.onRefresh();
                });
            }
            actionRow(rows, "App version", cfg.versionLabel(), hs.updateAvailable != null ? "Update" : "OK", accent,
                    () -> { if (hs.updateAvailable != null) host.onInstallUpdate(); });
            actionRow(rows, "Launcher background", hasCustomBackground() ? "Custom image active" : "Game cover art",
                    "Choose", accent, this::pickBackground);
            if (hasCustomBackground()) {
                actionRow(rows, "Reset background", "Restore game cover art", "Reset", accent, () -> {
                    clearBackground();
                    host.onRefresh();
                });
            }
        } else if (settingsCategory == 5) { // Games
            actionRow(rows, "Game ROM", hs.romSummary != null ? hs.romSummary : "Not installed", "Choose", accent,
                    host::onPickRom);
            actionRow(rows, "Save file (.sav)", "Import or export battery save", "Manage", accent, host::onSaveFile);
            if (cfg.shell && hs.hasRom) {
                actionRow(rows, "Compiled game binary", hs.hasModule ? "Built" : "Not built", "Rebuild", accent,
                        host::onBuildGame);
            }
            if (registry.isSuite() && hs.hasRom) {
                actionRow(rows, "Uninstall " + cfg.shortTitle, "Keeps saves and save states", "Uninstall", accent,
                        host::onUninstall);
            }
            if (hs.showMoveFromStandalone) {
                actionRow(rows, "Import standalone data", "Copy saves & settings from standalone app", "Import", accent,
                        host::onMoveFromStandalone);
            }
            if (hs.showMoveToSuite) {
                actionRow(rows, "Export to Phantom Tracks", "Move saves to the unified app", "Export", accent,
                        host::onExportSuiteBundle);
            }
        } else if (settingsCategory == 6) { // Advanced (Dev tools + Test States + Logs)
            toggleRow(rows, "Dev menu (in-game)", gamePrefs.getBoolean("dev", false), accent, v -> {
                gamePrefs.edit().putBoolean("dev", v).apply();
                host.onRefresh();
            });
            toggleRow(rows, "Performance log", gamePrefs.getBoolean("perf_log", false), accent, v -> {
                gamePrefs.edit().putBoolean("perf_log", v).apply();
                host.onRefresh();
            });
            actionRow(rows, "View / share log.txt", "Inspect runtime diagnostics", "Open", accent, host::onViewLog);
            actionRow(rows, "Report a bug", "Attach log and open GitHub Issues", "Report", accent, host::onReportBug);
            if (gamePrefs.getBoolean("dev", false)) {  // (as on PC: only with the Dev menu on)
                actionRow(rows, "Dev saves (.zip)", "A save pack for the Dev menu's Story saves (both games)", "Import",
                        accent, host::onImportSavePack);
            }
            actionRow(rows, "Import test state (.state)", "Add state to teststates/ for quick launch", "Import", accent,
                    host::onImportTestState);
            for (File st : hs.testStates) {
                actionRow(rows, st.getName(), "Launch directly with --dev --load-state", "Launch", accent,
                        () -> host.onLaunchTestState(st));
            }
        }

        sv.addView(rows);
        if (settingsScrollY > 0) {
            final int targetY = settingsScrollY;
            sv.getViewTreeObserver().addOnPreDrawListener(new android.view.ViewTreeObserver.OnPreDrawListener() {
                @Override public boolean onPreDraw() {
                    sv.getViewTreeObserver().removeOnPreDrawListener(this);
                    sv.scrollTo(0, targetY);
                    sv.getViewTreeObserver().addOnScrollChangedListener(() -> settingsScrollY = sv.getScrollY());
                    return true;
                }
            });
        } else {
            sv.getViewTreeObserver().addOnScrollChangedListener(() -> settingsScrollY = sv.getScrollY());
        }
        card.addView(sv, new LinearLayout.LayoutParams(-1, 0, 1));

        // Card footer with Restore defaults
        final LinearLayout foot = new LinearLayout(a);
        foot.setOrientation(LinearLayout.HORIZONTAL);
        foot.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        foot.setPadding(0, dp(8), 0, 0);
        final TextView restore = chipView("Restore defaults", false, accent, () -> {
            ScopedPrefs.restoreCategoryDefaults(a, registry, settingsScope, settingsCategory, cfg.gpuDefault);
            host.onRefresh();
        });
        foot.addView(restore, new LinearLayout.LayoutParams(dp(150), dp(34)));
        card.addView(foot);

        wrap.addView(card, cardLp);
        return wrap;
    }

    // ---- Visual Controller Mapping View -----------------------------------------------------------------------------

    private View buildControllerMap(int accent, Host host, boolean landscape) {
        final SharedPreferences sp = ScopedPrefs.prefsForScope(a, registry, settingsScope);
        final PadMap pm = PadMap.parse(sp.getString(PadMap.PREF, null));
        final int layout = pm.layout();

        final LinearLayout wrap = new LinearLayout(a);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setPadding(dp(18), dp(14), dp(18), dp(12));

        // Header row: Back button + Title + Presets
        final LinearLayout header = new LinearLayout(a);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        final TextView backBtn = chipView("\u2190 Back", false, accent, () -> {
            selectedDsBtn = -1;
            page = PAGE_SETTINGS;
            settingsCategory = 2;
            host.onRefresh();
        });
        final LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(dp(84), dp(34));
        blp.setMargins(0, 0, dp(12), 0);
        header.addView(backBtn, blp);

        final LinearLayout titleCol = new LinearLayout(a);
        titleCol.setOrientation(LinearLayout.VERTICAL);
        titleCol.addView(text("Controller Mapping", 19, TEXT, true));
        final String hintText = selectedDsBtn >= 0
                ? "Selected DS \"" + PadMap.DS_NAMES[selectedDsBtn] + "\" — press a gamepad button or tap a target"
                : "Applies to " + scopeLabel() + " • Tap a button to swap";
        titleCol.addView(text(hintText, 11.5f, selectedDsBtn >= 0 ? accent : MUTED, selectedDsBtn >= 0));
        header.addView(titleCol, new LinearLayout.LayoutParams(0, -2, 1));

        // Preset chips (Nintendo / Xbox)
        final TextView nintendoChip = chipView("Nintendo", layout == 0, accent, () -> {
            final PadMap n = PadMap.parse(null);
            // PadMap.parse(null) defaults to XBOX, so pass NINTENDO explicitly
            ScopedPrefs.putEveryGame(a, registry, PadMap.PREF,
                    String.join(",", PadMap.NINTENDO));
            selectedDsBtn = -1;
            host.onRefresh();
        });
        final LinearLayout.LayoutParams nlp = new LinearLayout.LayoutParams(dp(92), dp(34));
        nlp.setMargins(dp(6), 0, dp(6), 0);
        header.addView(nintendoChip, nlp);

        final TextView xboxChip = chipView("Xbox", layout == 1, accent, () -> {
            ScopedPrefs.putEveryGame(a, registry, PadMap.PREF,
                    String.join(",", PadMap.XBOX));
            selectedDsBtn = -1;
            host.onRefresh();
        });
        header.addView(xboxChip, new LinearLayout.LayoutParams(dp(74), dp(34)));
        wrap.addView(header, new LinearLayout.LayoutParams(-1, -2));

        // Main card containing visual controller + bindings list
        final LinearLayout body = new LinearLayout(a);
        body.setOrientation(landscape ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        final LinearLayout.LayoutParams bodyLp = new LinearLayout.LayoutParams(-1, 0, 1);
        bodyLp.setMargins(0, dp(10), 0, 0);

        // Visual controller card
        final LinearLayout diagramCard = new LinearLayout(a);
        diagramCard.setOrientation(LinearLayout.VERTICAL);
        diagramCard.setBackground(pillDrawable(CARD, BORDER, 12));
        diagramCard.setPadding(dp(8), dp(8), dp(8), dp(8));

        final ControllerDiagramView diagram = new ControllerDiagramView(a);
        diagram.bind(pm, accent, selectedDsBtn, padId -> {
            if (selectedDsBtn >= 0) {
                pm.bind(selectedDsBtn, padId);
                ScopedPrefs.putEveryGame(a, registry, PadMap.PREF, pm.toString());
                selectedDsBtn = -1;
            } else {
                for (int i = 0; i < pm.pad.length; i++) {
                    if (padId.equals(pm.pad[i])) {
                        selectedDsBtn = i;
                        break;
                    }
                }
            }
            host.onRefresh();
        });
        diagramCard.addView(diagram, new LinearLayout.LayoutParams(-1, -1));

        // Bindings list card
        final LinearLayout listCard = new LinearLayout(a);
        listCard.setOrientation(LinearLayout.VERTICAL);
        listCard.setBackground(pillDrawable(CARD, BORDER, 12));
        listCard.setPadding(dp(12), dp(10), dp(12), dp(10));

        final ScrollView listScroll = new ScrollView(a);
        final LinearLayout listRows = new LinearLayout(a);
        listRows.setOrientation(LinearLayout.VERTICAL);

        for (int i = 0; i < PadMap.DS_NAMES.length; i++) {
            final int idx = i;
            final boolean sel = (selectedDsBtn == i);
            final LinearLayout row = new LinearLayout(a);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setPadding(dp(10), dp(8), dp(10), dp(8));
            row.setBackground(pillDrawable(sel ? blendAlpha(accent, CARD, 0x33) : BG, sel ? accent : BORDER, 8));
            row.setFocusable(true);
            row.setClickable(true);
            row.setOnClickListener(v -> {
                selectedDsBtn = (selectedDsBtn == idx) ? -1 : idx;
                host.onRefresh();
            });

            final TextView dsBadge = text(PadMap.DS_NAMES[i], 12, sel ? INK : TEXT, true);
            dsBadge.setGravity(Gravity.CENTER);
            dsBadge.setBackground(pillDrawable(sel ? accent : CARD_HOVER, sel ? accent : BORDER, 6));
            dsBadge.setPadding(dp(6), dp(4), dp(6), dp(4));
            final LinearLayout.LayoutParams dblp = new LinearLayout.LayoutParams(dp(58), -2);
            dblp.setMargins(0, 0, dp(10), 0);
            row.addView(dsBadge, dblp);

            final TextView physTv = text(PadMap.label(pm.pad[i]), 12.5f, sel ? TEXT : MUTED, sel);
            row.addView(physTv, new LinearLayout.LayoutParams(0, -2, 1));

            final TextView stateTv = text(sel ? "Listening\u2026" : "Swap", 11, sel ? accent : DIM, sel);
            row.addView(stateTv);

            final LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(-1, -2);
            rlp.setMargins(0, 0, 0, dp(6));
            listRows.addView(row, rlp);
        }
        listScroll.addView(listRows);
        listCard.addView(listScroll, new LinearLayout.LayoutParams(-1, -1));

        if (landscape) {
            final LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(0, -1, 1.35f);
            dlp.setMargins(0, 0, dp(10), 0);
            body.addView(diagramCard, dlp);
            body.addView(listCard, new LinearLayout.LayoutParams(0, -1, 1f));
        } else {
            final LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(-1, dp(230));
            dlp.setMargins(0, 0, 0, dp(10));
            body.addView(diagramCard, dlp);
            body.addView(listCard, new LinearLayout.LayoutParams(-1, 0, 1));
        }

        wrap.addView(body, bodyLp);
        return wrap;
    }

    private String gamesSummary() {
        final List<GameConfig> games = registry.games();
        if (games.isEmpty()) return "supported DS titles";
        if (games.size() == 1) return games.get(0).shortTitle;
        final StringBuilder sb = new StringBuilder();
        for (int i = 0; i < games.size(); i++) {
            if (i > 0) sb.append(i == games.size() - 1 ? " and " : ", ");
            sb.append(games.get(i).shortTitle);
        }
        return sb.toString();
    }

    // ---- About View -------------------------------------------------------------------------------------------------

    private View buildAbout(int accent, Host host, boolean landscape) {
        final ScrollView sv = new ScrollView(a);
        final LinearLayout wrap = new LinearLayout(a);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setPadding(dp(20), dp(16), dp(20), dp(20));

        wrap.addView(text("About", 20, TEXT, true));
        final TextView sub = text("Phantom Tracks unified DS static recompilation suite.", 12, MUTED, false);
        sub.setPadding(0, dp(2), 0, dp(12));
        wrap.addView(sub);

        final LinearLayout grid = new LinearLayout(a);
        grid.setOrientation(landscape ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);

        final LinearLayout left = new LinearLayout(a);
        left.setOrientation(LinearLayout.VERTICAL);
        left.setBackground(pillDrawable(CARD, BORDER, 12));
        left.setPadding(dp(16), dp(16), dp(16), dp(16));
        left.addView(text("Phantom Tracks", 18, TEXT, true));
        final TextView ver = text("Build " + cfg.versionLabel(), 12, accent, true);
        ver.setPadding(0, dp(2), 0, dp(10));
        left.addView(ver);
        left.addView(text("Native Android & PC port suite for " + gamesSummary() + ".\n\n"
                + "Includes no original Nintendo game data. Plays exclusively from your own dumped .nds ROMs.",
                12, MUTED, false));
        final TextView gh = chipView("Open GitHub Repository", false, accent, host::onOpenGitHub);
        final LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, dp(38));
        blp.setMargins(0, dp(12), 0, 0);
        left.addView(gh, blp);
        final TextView rb = chipView("Report a Bug / Issue", false, accent, host::onReportBug);
        final LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(-1, dp(38));
        rlp.setMargins(0, dp(8), 0, 0);
        left.addView(rb, rlp);

        final LinearLayout right = new LinearLayout(a);
        right.setOrientation(LinearLayout.VERTICAL);
        right.setBackground(pillDrawable(CARD, BORDER, 12));
        right.setPadding(dp(16), dp(16), dp(16), dp(16));
        right.addView(text("Credits & Open Source", 15, TEXT, true));
        final String[][] credits = {
                {"melonDS (GPLv3)", "ARM7, GPU, and audio core emulation"},
                {"SDL3", "Cross-platform windowing, rendering, and input"},
                {"TinyCC", "Embedded runtime C compiler for ROM modules"},
                {"Inter Font", "UI and HD dialogue typography"},
                {"stb_truetype", "Single-header TrueType font rasterizer"},
        };
        for (String[] c : credits) {
            final LinearLayout cr = new LinearLayout(a);
            cr.setOrientation(LinearLayout.VERTICAL);
            cr.setBackground(pillDrawable(BG, BORDER, 8));
            cr.setPadding(dp(10), dp(8), dp(10), dp(8));
            final LinearLayout.LayoutParams crlp = new LinearLayout.LayoutParams(-1, -2);
            crlp.setMargins(0, dp(8), 0, 0);
            cr.addView(text(c[0], 13, TEXT, true));
            cr.addView(text(c[1], 11, MUTED, false));
            right.addView(cr, crlp);
        }

        if (landscape) {
            final LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(0, -2, 1);
            llp.setMargins(0, 0, dp(12), 0);
            grid.addView(left, llp);
            grid.addView(right, new LinearLayout.LayoutParams(0, -2, 1));
        } else {
            final LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(-1, -2);
            llp.setMargins(0, 0, 0, dp(12));
            grid.addView(left, llp);
            grid.addView(right, new LinearLayout.LayoutParams(-1, -2));
        }
        wrap.addView(grid);
        sv.addView(wrap);
        return sv;
    }

    // ---- Settings Row Helpers ---------------------------------------------------------------------------------------

    private String scopeLabel() {
        if (!registry.isSuite() || settingsScope == 0) {
            return registry.isSuite() ? "All games (shared)" : cfg.shortTitle;
        }
        return registry.games().get(Math.max(0, Math.min(registry.games().size() - 1, settingsScope - 1))).shortTitle;
    }

    private void stepperRow(LinearLayout parent, String label, String value, int accent,
                            Runnable onPrev, Runnable onNext) {
        final LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(7), 0, dp(7));
        row.addView(text(label, 13, TEXT, false), new LinearLayout.LayoutParams(0, -2, 1));

        final TextView prev = chipView("<", false, accent, onPrev);
        row.addView(prev, new LinearLayout.LayoutParams(dp(34), dp(32)));
        final TextView val = text(value, 13, TEXT, true);
        val.setGravity(Gravity.CENTER);
        row.addView(val, new LinearLayout.LayoutParams(dp(116), -2));
        final TextView next = chipView(">", false, accent, onNext);
        row.addView(next, new LinearLayout.LayoutParams(dp(34), dp(32)));
        parent.addView(row);
    }

    private interface BoolCb { void onChanged(boolean v); }

    private void toggleRow(LinearLayout parent, String label, boolean on, int accent, BoolCb cb) {
        final LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(7), 0, dp(7));
        row.addView(text(label, 13, TEXT, false), new LinearLayout.LayoutParams(0, -2, 1));
        final TextView pill = chipView(on ? "On" : "Off", on, accent, () -> cb.onChanged(!on));
        row.addView(pill, new LinearLayout.LayoutParams(dp(64), dp(30)));
        parent.addView(row);
    }

    private void actionRow(LinearLayout parent, String label, String sub, String btnText, int accent, Runnable onClick) {
        final LinearLayout row = new LinearLayout(a);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(7), 0, dp(7));

        final LinearLayout col = new LinearLayout(a);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(text(label, 13, TEXT, false));
        if (sub != null && !sub.isEmpty()) col.addView(text(sub, 11, MUTED, false));
        row.addView(col, new LinearLayout.LayoutParams(0, -2, 1));

        final TextView btn = chipView(btnText, false, accent, onClick);
        row.addView(btn, new LinearLayout.LayoutParams(dp(96), dp(32)));
        parent.addView(row);
    }

    // ---- Controller Mapping Dialog (Single source of truth: SharedPreferences PadMap.PREF) --------------------------

    void controls(SharedPreferences p, Runnable back) {
        final PadMap pm = PadMap.parse(p.getString(PadMap.PREF, null));
        final String[] names = {"A", "B", "X", "Y", "L", "R", "Start", "Select", "Up", "Down", "Left", "Right"};
        final String[] items = new String[names.length + 2];
        items[0] = "Preset: Nintendo layout";
        items[1] = "Preset: Xbox layout";
        for (int i = 0; i < names.length; i++) {
            items[i + 2] = names[i] + ": " + PadMap.label(pm.pad[i]);
        }
        dialog().setTitle("Controller mapping").setItems(items, (d, w) -> {
            if (w == 0) {
                final PadMap n = PadMap.parse(null);
                ScopedPrefs.putEveryGame(a, registry, PadMap.PREF, n.toString());
                controls(p, back);
            } else if (w == 1) {
                final PadMap x = PadMap.parse("south,east,west,north,lb,rb,start,back,up,down,left,right");
                ScopedPrefs.putEveryGame(a, registry, PadMap.PREF, x.toString());
                controls(p, back);
            } else {
                final int ds = w - 2;
                final AlertDialog wait = dialog().setTitle("Bind " + names[ds])
                        .setMessage("Press the controller button to bind to " + names[ds] + ".")
                        .setNegativeButton("Cancel", (dd, ww) -> controls(p, back))
                        .create();
                wait.setOnKeyListener((dd, keyCode, ev) -> {
                    if (ev.getAction() != KeyEvent.ACTION_DOWN) return false;
                    final String padBtn = PadMap.fromKeyCode(keyCode);
                    if (padBtn == null) return false;
                    pm.bind(ds, padBtn);
                    ScopedPrefs.putEveryGame(a, registry, PadMap.PREF, pm.toString());
                    wait.dismiss();
                    controls(p, back);
                    return true;
                });
                wait.show();
            }
        }).setPositiveButton("Done", (d, w) -> back.run()).setOnCancelListener(d -> back.run()).show();
    }

    // ---- Shared Utilities (used by GameMenu & NtrLauncherActivity) --------------------------------------------------

    private static final String[] USA_LANG_VALUES = {"auto", "en", "fr", "es"};
    private static final String[] USA_LANG_LABELS = {"Auto (system)", "English", "Fran\u00e7ais", "Espa\u00f1ol"};
    private static final String[] EUR_LANG_VALUES = {"auto", "en", "fr", "de", "it", "es"};
    private static final String[] EUR_LANG_LABELS = {"Auto (system)", "English", "Fran\u00e7ais", "Deutsch", "Italiano", "Espa\u00f1ol"};

    static boolean isEuropeRom(File filesDir, String romRelPath, String europeGameCode) {
        if (europeGameCode == null || europeGameCode.length() < 4) return false;
        final File rom = new File(filesDir, romRelPath);
        if (!rom.isFile() || rom.length() < 16) return false;
        try (FileInputStream in = new FileInputStream(rom)) {
            final byte[] head = new byte[16];
            if (in.read(head) < 16) return false;
            return new String(head, 12, 4, StandardCharsets.US_ASCII).equals(europeGameCode);
        } catch (IOException e) {
            return false;
        }
    }

    private static int langIndex(String[] values, String code) {
        for (int i = 0; i < values.length; i++) if (values[i].equals(code)) return i;
        return 0;
    }

    static String summary(SharedPreferences p, boolean gpuDefault) {
        final boolean gpu = p.getBoolean("gpu", gpuDefault);
        final boolean compute = gpu && p.getBoolean("compute", true);
        final int scale = p.getInt("scale", 2) >= 4 ? 4 : 2;
        return (compute ? "Compute " + scale + "\u00d7" : gpu ? "OpenGL " + scale + "\u00d7" : "Software")
                + (p.getBoolean("smooth", false) ? ", smooth" : "")
                + (p.getBoolean("wide", false) && gpu ? ", wide" : "");
    }

    boolean hasCustomBackground() { return new File(filesDir(), BG_FILE).isFile(); }

    void clearBackground() { new File(filesDir(), BG_FILE).delete(); }

    void pickBackground() {
        final Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("image/*");
        a.startActivityForResult(i, REQUEST_BACKGROUND);
    }

    String importBackground(Uri uri) {
        final File dst = new File(filesDir(), BG_FILE), tmp = new File(filesDir(), BG_FILE + ".tmp");
        try (InputStream in = a.getContentResolver().openInputStream(uri)) {
            if (in == null) return "Could not open that file.";
            final File parent = dst.getParentFile();
            if (parent != null) parent.mkdirs();
            try (OutputStream out = new FileOutputStream(tmp)) {
                final byte[] buf = new byte[65536];
                int n;
                while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            }
            if (BitmapFactory.decodeFile(tmp.getAbsolutePath()) == null) {
                tmp.delete();
                return "That file is not a picture the phone can read.";
            }
            if (!tmp.renameTo(dst)) {
                tmp.delete();
                return "Could not save the background.";
            }
            return null;
        } catch (IOException e) {
            tmp.delete();
            return "Could not read that file: " + e.getMessage();
        }
    }

    private Bitmap loadCoverOrBackground() {
        final File bg = new File(filesDir(), BG_FILE);
        if (bg.isFile()) {
            Bitmap b = BitmapFactory.decodeFile(bg.getAbsolutePath());
            if (b != null) return b;
        }
        int id = a.getResources().getIdentifier("cover_" + cfg.gameId, "drawable", a.getPackageName());
        if (id == 0) id = a.getResources().getIdentifier("launcher_cover", "drawable", a.getPackageName());
        if (id != 0) {
            final Bitmap b = BitmapFactory.decodeResource(a.getResources(), id);
            if (b != null) return b;
        }
        final File res = new File(filesDir(), "states/resume.png");
        if (res.isFile()) return BitmapFactory.decodeFile(res.getAbsolutePath());
        return null;
    }

    AlertDialog.Builder dialog() {
        return new AlertDialog.Builder(a, android.R.style.Theme_DeviceDefault_Dialog_Alert);
    }

    TextView text(String s, float sp, int color, boolean bold) {
        final TextView t = new TextView(a);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private TextView chipView(String label, boolean active, int accent, Runnable onClick) {
        final TextView t = text(label, 12, active ? INK : TEXT, active);
        t.setGravity(Gravity.CENTER);
        t.setPadding(dp(12), dp(6), dp(12), dp(6));
        t.setBackground(pillDrawable(active ? accent : BG, active ? accent : BORDER, 8));
        t.setFocusable(true);
        t.setClickable(true);
        t.setOnClickListener(v -> onClick.run());
        return t;
    }

    private Drawable pillDrawable(int fill, int stroke, float radiusDp) {
        final GradientDrawable normal = new GradientDrawable();
        normal.setColor(fill);
        normal.setStroke(dp(1), stroke);
        normal.setCornerRadius(dp(radiusDp));

        final GradientDrawable focused = new GradientDrawable();
        focused.setColor(fill == Color.TRANSPARENT ? CARD_HOVER : fill);
        focused.setStroke(dp(2), TEXT);
        focused.setCornerRadius(dp(radiusDp));

        final StateListDrawable sld = new StateListDrawable();
        sld.addState(new int[] {android.R.attr.state_focused}, focused);
        sld.addState(new int[0], normal);
        return sld;
    }

    private static int blendAlpha(int fg, int bg, int alpha) {
        final int a = alpha & 0xFF;
        final int r = ((Color.red(fg) * a) + (Color.red(bg) * (255 - a))) / 255;
        final int g = ((Color.green(fg) * a) + (Color.green(bg) * (255 - a))) / 255;
        final int b = ((Color.blue(fg) * a) + (Color.blue(bg) * (255 - a))) / 255;
        return Color.rgb(r, g, b);
    }

    // ---- Styled Build Progress Dialog --------------------------------------------------------------------------------

    static final class BuildDialog {
        final AlertDialog dialog;
        private final TextView stageView;
        private final TextView pctView;
        private final TextView timeView;
        private final BuildProgressView bar;
        private final LinearLayout[] stagePills;
        private final View[] stageDots;
        private final TextView[] stageLabels;
        private final int accent;
        private final LauncherLook look;

        BuildDialog(AlertDialog dialog, TextView stageView, TextView pctView, TextView timeView,
                    BuildProgressView bar, LinearLayout[] stagePills, View[] stageDots,
                    TextView[] stageLabels, int accent, LauncherLook look) {
            this.dialog = dialog;
            this.stageView = stageView;
            this.pctView = pctView;
            this.timeView = timeView;
            this.bar = bar;
            this.stagePills = stagePills;
            this.stageDots = stageDots;
            this.stageLabels = stageLabels;
            this.accent = accent;
            this.look = look;
        }

        boolean isShowing() { return dialog.isShowing(); }

        void dismiss() { dialog.dismiss(); }

        void update(int stageIndex, String stageLabel, int percent, long elapsedSec) {
            final int p = Math.max(0, Math.min(100, percent));
            stageView.setText(stageLabel);
            pctView.setText(p + "%");
            timeView.setText(String.format(Locale.US, "%d:%02d", elapsedSec / 60, elapsedSec % 60));
            bar.setTargetProgress(p);
            for (int i = 0; i < stagePills.length; i++) {
                final boolean isDone = i < stageIndex;
                final boolean isActive = i == stageIndex;
                final GradientDrawable bg = new GradientDrawable();
                bg.setColor(isActive ? blendAlpha(accent, CARD, 36) : RAIL);
                bg.setStroke(look.dp(1), isActive ? blendAlpha(accent, CARD, 150) : BORDER);
                bg.setCornerRadius(look.dp(8));
                stagePills[i].setBackground(bg);

                final GradientDrawable dot = new GradientDrawable();
                dot.setShape(GradientDrawable.OVAL);
                dot.setColor(isDone ? GOOD : isActive ? accent : DIM);
                stageDots[i].setBackground(dot);
                stageLabels[i].setTextColor(isDone || isActive ? TEXT : DIM);
            }
        }
    }

    BuildDialog showBuildDialog(String title, String compilerTag, String footerNote, int accent) {
        final LinearLayout card = new LinearLayout(a);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(20), dp(18), dp(20), dp(18));
        final GradientDrawable cardBg = new GradientDrawable();
        cardBg.setColor(CARD);
        cardBg.setStroke(dp(1), BORDER);
        cardBg.setCornerRadius(dp(14));
        card.setBackground(cardBg);

        // Header: title + compiler tag pill
        final LinearLayout hdr = new LinearLayout(a);
        hdr.setOrientation(LinearLayout.HORIZONTAL);
        hdr.setGravity(Gravity.CENTER_VERTICAL);
        final TextView titleV = text(title, 16, TEXT, true);
        hdr.addView(titleV, new LinearLayout.LayoutParams(0, -2, 1));
        if (compilerTag != null && !compilerTag.isEmpty()) {
            final TextView tag = text(compilerTag, 11, accent, true);
            tag.setPadding(dp(10), dp(4), dp(10), dp(4));
            final GradientDrawable tagBg = new GradientDrawable();
            tagBg.setColor(RAIL);
            tagBg.setStroke(dp(1), blendAlpha(accent, CARD, 130));
            tagBg.setCornerRadius(dp(12));
            tag.setBackground(tagBg);
            hdr.addView(tag);
        }
        card.addView(hdr);

        // 3-stage pills: Recompile -> Compile -> Link
        final String[] names = {"Recompile", "Compile", "Link"};
        final LinearLayout stageRow = new LinearLayout(a);
        stageRow.setOrientation(LinearLayout.HORIZONTAL);
        final LinearLayout[] pills = new LinearLayout[3];
        final View[] dots = new View[3];
        final TextView[] labels = new TextView[3];
        for (int i = 0; i < 3; i++) {
            final LinearLayout pill = new LinearLayout(a);
            pill.setOrientation(LinearLayout.HORIZONTAL);
            pill.setGravity(Gravity.CENTER_VERTICAL);
            pill.setPadding(dp(10), dp(6), dp(10), dp(6));

            final View dot = new View(a);
            final LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(7), dp(7));
            dlp.setMargins(0, 0, dp(6), 0);
            pill.addView(dot, dlp);

            final TextView lbl = text(names[i], 11, DIM, true);
            pill.addView(lbl);

            pills[i] = pill;
            dots[i] = dot;
            labels[i] = lbl;

            final LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(0, -2, 1);
            if (i < 2) plp.setMargins(0, 0, dp(6), 0);
            stageRow.addView(pill, plp);
        }
        final LinearLayout.LayoutParams srlp = new LinearLayout.LayoutParams(-1, -2);
        srlp.setMargins(0, dp(14), 0, dp(14));
        card.addView(stageRow, srlp);

        // Stage label + percentage + elapsed timer
        final LinearLayout info = new LinearLayout(a);
        info.setOrientation(LinearLayout.HORIZONTAL);
        info.setGravity(Gravity.CENTER_VERTICAL);
        final TextView stageV = text("Recompiling your ROM\u2026", 13, TEXT, false);
        final TextView pctV = text("0%", 14, accent, true);
        final TextView timeV = text("0:00", 12, MUTED, false);
        pctV.setPadding(dp(8), 0, dp(8), 0);
        info.addView(stageV, new LinearLayout.LayoutParams(0, -2, 1));
        info.addView(pctV);
        info.addView(timeV);
        card.addView(info);

        // Animated progress bar
        final BuildProgressView bar = new BuildProgressView(a, accent, dp(1));
        final LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, dp(12));
        blp.setMargins(0, dp(10), 0, 0);
        card.addView(bar, blp);

        if (footerNote != null && !footerNote.isEmpty()) {
            final TextView noteV = text(footerNote, 11, MUTED, false);
            noteV.setPadding(0, dp(12), 0, 0);
            card.addView(noteV);
        }

        final AlertDialog dlg = dialog().setView(card).setCancelable(false).create();
        if (dlg.getWindow() != null) {
            dlg.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
        }
        dlg.show();
        final BuildDialog bd = new BuildDialog(dlg, stageV, pctV, timeV, bar, pills, dots, labels, accent, this);
        bd.update(0, "Recompiling your ROM\u2026", 0, 0);
        return bd;
    }

    private static final class BuildProgressView extends View {
        private final int accent;
        private final float densityPx;
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final RectF rect = new RectF();
        private final RectF fillRect = new RectF();
        private float targetPct = 0f;
        private float smoothPct = 0f;

        BuildProgressView(Context ctx, int accent, float densityPx) {
            super(ctx);
            this.accent = accent;
            this.densityPx = Math.max(1f, densityPx);
        }

        void setTargetProgress(int pct) {
            final float clamped = Math.max(0f, Math.min(100f, pct));
            if (clamped < smoothPct - 5f) smoothPct = clamped;
            targetPct = clamped;
        }

        @Override
        protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            final float w = getWidth(), h = getHeight();
            if (w <= 0 || h <= 0) return;
            final float r = h * 0.5f;

            // Smooth interpolation
            final float diff = targetPct - smoothPct;
            if (Math.abs(diff) <= 0.15f) smoothPct = targetPct;
            else smoothPct += diff * 0.18f;

            // Track
            rect.set(0, 0, w, h);
            paint.setShader(null);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(BG);
            canvas.drawRoundRect(rect, r, r, paint);

            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(densityPx);
            paint.setColor(BORDER);
            canvas.drawRoundRect(rect, r, r, paint);
            paint.setStyle(Paint.Style.FILL);

            final long now = System.currentTimeMillis();
            if (smoothPct < 1.5f) {
                final float segW = w * 0.28f;
                final float t = (float) (0.5 - 0.5 * Math.cos(now * 0.0042));
                final float sx = t * (w - segW);
                fillRect.set(sx, densityPx, sx + segW, h - densityPx);
                paint.setColor(accent);
                canvas.drawRoundRect(fillRect, r, r, paint);
            } else {
                final float fw = Math.min(w, Math.max(h, w * smoothPct / 100f));
                fillRect.set(0, 0, fw, h);
                paint.setColor(accent);
                canvas.drawRoundRect(fillRect, r, r, paint);

                // Sliding shimmer highlight
                final float phase = (now % 1600L) / 1600f;
                final float sheenW = 64f * densityPx;
                final float sx = -sheenW + phase * (fw + sheenW * 2f);
                paint.setShader(new LinearGradient(sx, 0, sx + sheenW, 0,
                        new int[] {0x00FFFFFF, 0x44FFFFFF, 0x00FFFFFF}, null, Shader.TileMode.CLAMP));
                canvas.drawRoundRect(fillRect, r, r, paint);
                paint.setShader(null);
            }
            postInvalidateOnAnimation();
        }
    }
}
