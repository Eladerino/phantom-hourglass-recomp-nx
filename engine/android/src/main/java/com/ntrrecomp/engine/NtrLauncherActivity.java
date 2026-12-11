package com.ntrrecomp.engine;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.KeyEvent;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/**
 * The start screen: bring in your own DS ROM (and, if you like, a save from another emulator), then play. The ROM
 * and the save are copied into the app's own storage; the originals are only read. A save is never overwritten without
 * a dated backup next to it.
 */
public class NtrLauncherActivity extends Activity {
    private static final int PICK_ROM = 1, PICK_SAVE = 2, EXPORT_SAVE = 3, PICK_MODULE = 4, PICK_OLD_ROM = 5,
            EXPORT_SUITE_BUNDLE = 6, IMPORT_SUITE_BUNDLE = 7, PICK_TEST_STATE = 8, PICK_SAVE_PACK = 9;

    private static final String MODULE_HELP = "The game is compiled from your ROM on this phone once, so nothing from "
            + "the game is downloaded. It takes a few minutes, once.";

    private static final String SUITE_PREFS = "suite_prefs", PREF_SELECTED_GAME = "selected_game";

    private GameRegistry registry;
    private GameConfig cfg;
    private LauncherLook look;
    private boolean building;

    private File gameFiles() { return GameRegistry.filesDir(this, cfg); }

    private File rom() { return new File(gameFiles(), cfg.romRelPath); }

    /** The recompiled game, for a shell APK (cfg.shell): frontend main.cpp loads it from here when present. */
    private File module() { return new File(gameFiles(), "game/" + cfg.moduleLibName); }

    /** Which app install the game module was built by (lastUpdateTime:versionCode); a newer app rebuilds it. */
    private File moduleStamp() { return new File(gameFiles(), "game/built-for.txt"); }

    private String appStamp() { return GameBuilder.appStamp(this); }

    /** True when the app was updated since the game was built (the new engine needs the game built again). A module
     *  without a stamp (copied in by the PC scripts, or built before stamps) is taken as current. */
    private boolean moduleStale() {
        if (!cfg.shell || !module().isFile() || !moduleStamp().isFile()) return false;
        try (BufferedReader r = new BufferedReader(new FileReader(moduleStamp()))) {
            final String line = r.readLine();
            return line == null || !line.trim().equals(appStamp());
        } catch (IOException e) {
            return false;
        }
    }

    private File save() { return new File(gameFiles(), cfg.saveRelPath); }

    /** The resume state the game writes when it quits or goes to the background (frontend main.cpp). */
    private File resume(String ext) { return new File(gameFiles(), "states/resume." + ext); }

    /** Intent extra from the game (NtrGameActivity.restartWithResume): continue it again at once, in a fresh process. */
    static final String EXTRA_RELAUNCH = "relaunch";

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
    }

    /** Continue, once the old game process has exited (SDL's native side starts once per process), or after 4 s. */
    private void relaunchWhenGameGone(long until) {
        boolean alive = false;
        final android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
        final java.util.List<android.app.ActivityManager.RunningAppProcessInfo> procs = am.getRunningAppProcesses();
        if (procs != null)
            for (android.app.ActivityManager.RunningAppProcessInfo p : procs)
                if (p.processName.equals(getPackageName() + ":game")) alive = true;
        if (alive && System.currentTimeMillis() < until) {
            getWindow().getDecorView().postDelayed(() -> relaunchWhenGameGone(until), 100);
            return;
        }
        startActivity(new Intent(this, cfg.gameActivityClass)
                .putExtra(NtrGameActivity.EXTRA_GAME_ID, cfg.gameId)
                .putExtra(NtrGameActivity.EXTRA_CONTINUE, true));
    }

    private void launchGame(Intent intent) {
        intent.putExtra(NtrGameActivity.EXTRA_GAME_ID, cfg.gameId);
        startActivity(intent);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        registry = GameRegistry.of(this);
        final String savedId = getSharedPreferences(SUITE_PREFS, MODE_PRIVATE).getString(PREF_SELECTED_GAME, "");
        cfg = registry.byId(savedId);
        look = new LauncherLook(this, cfg);
        setContentView(look.root);
        refresh();
    }

    private void selectGame(GameConfig next) {
        if (next == cfg) return;
        cfg = next;
        getSharedPreferences(SUITE_PREFS, MODE_PRIVATE).edit().putString(PREF_SELECTED_GAME, cfg.gameId).apply();
        look.setGameConfig(cfg);
        refresh();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (!building && registry != null && registry.isSuite() &&
                (keyCode == KeyEvent.KEYCODE_BUTTON_L1 || keyCode == KeyEvent.KEYCODE_BUTTON_R1)) {
            final java.util.List<GameConfig> list = registry.games();
            if (list.size() > 1) {
                int idx = 0;
                for (int i = 0; i < list.size(); i++) if (list.get(i) == cfg) { idx = i; break; }
                final int dir = (keyCode == KeyEvent.KEYCODE_BUTTON_R1) ? 1 : -1;
                selectGame(list.get((idx + dir + list.size()) % list.size()));
                return true;
            }
        }
        return super.onKeyDown(keyCode, event);
    }

    @Override
    protected void onResume() {
        super.onResume();
        look.hideSystemBars();
        refresh();
        UpdateCheck.maybeCheck(this, cfg, prefs(), this::refresh);
        if (cfg.shell && !building && OptimizeService.running()) {
            if (!registry.isSuite() || cfg.gameId.equals(OptimizeService.activeGameId)) buildGame(false);
        }
        // (a migration's build of another ROM, left when its game ended without quitting: not needed any more)
        if (!building && !migrationReady) GameBuilder.deleteTree(Migrate.module(gameFiles(), cfg).getParentFile());
        // Benchmark from adb (the game activity is not exported): am start -n <pkg>/<LauncherActivity>
        //   --ei bench_frames 1320 [--ez bench_continue true]  ->  the game unpaced, quits after N frames, log "bench:".
        if (getIntent() != null && getIntent().getIntExtra("bench_frames", 0) > 0) {
            final int n = getIntent().getIntExtra("bench_frames", 0);
            final boolean cont = getIntent().getBooleanExtra("bench_continue", false);
            getIntent().removeExtra("bench_frames");
            // (--ez bench_paced true: at the DS's 60 fps like normal play, to see whether it holds and at what CPU cost)
            final boolean paced = getIntent().getBooleanExtra("bench_paced", false);
            launchGame(new Intent(this, cfg.gameActivityClass).putExtra("unpaced", !paced).putExtra("exit_after", n)
                    .putExtra(NtrGameActivity.EXTRA_CONTINUE, cont));
        }
        if (getIntent() != null && getIntent().getBooleanExtra(EXTRA_RELAUNCH, false)) {
            getIntent().removeExtra(EXTRA_RELAUNCH);
            if (resume("state").isFile()) relaunchWhenGameGone(System.currentTimeMillis() + 4000);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) look.hideSystemBars();
    }

    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent e) {
        return look.onKey(e) || super.dispatchKeyEvent(e);
    }

    @SuppressWarnings("deprecation")
    @Override
    public void onBackPressed() {
        if (look.handleBack()) return;
        super.onBackPressed();
    }

    private SharedPreferences prefs() { return getSharedPreferences(cfg.prefsName, MODE_PRIVATE); }

    /** Builds the start screen (LauncherLook: the KH Birth by Sleep port's style). */
    private void refresh() {
        final LauncherLook.HeroState hs = new LauncherLook.HeroState();
        hs.hasRom = rom().isFile();
        hs.hasModule = !cfg.shell || module().isFile();
        hs.hasResume = resume("state").isFile();
        if (hs.hasResume) hs.resumeTime = resumeTime();
        if (hs.hasRom) hs.romSummary = rom().getName() + " (" + (rom().length() >> 20) + " MB)";
        hs.foreignMigrateCount = hs.hasRom ? Migrate.foreign(gameFiles(), rom()).size() : 0;
        hs.updateAvailable = UpdateCheck.available(cfg, prefs());
        hs.showMoveFromStandalone = registry.isSuite() && !SuiteImporter.isImported(gameFiles());
        hs.showMoveToSuite = !registry.isSuite();
        final File tsDir = new File(gameFiles(), "teststates");
        final File[] tsFiles = tsDir.listFiles();
        if (tsFiles != null) {
            java.util.Arrays.sort(tsFiles);
            for (File f : tsFiles) {
                if (f.isFile() && f.getName().endsWith(".state")) hs.testStates.add(f);
            }
        }
        if (moduleStale() && !building && hs.hasRom) {
            look.root.post(() -> buildGame(true));
        }

        look.render(hs, new LauncherLook.Host() {
            @Override public void onSelectGame(GameConfig g) { selectGame(g); }
            @Override public void onContinue() {
                launchGame(new Intent(NtrLauncherActivity.this, cfg.gameActivityClass)
                        .putExtra(NtrGameActivity.EXTRA_CONTINUE, true));
            }
            @Override public void onStartGame() {
                launchGame(new Intent(NtrLauncherActivity.this, cfg.gameActivityClass));
            }
            @Override public void onBuildGame() { buildGame(false); }
            @Override public void onPickRom() { pick(PICK_ROM); }
            @Override public void onPickModule() { pick(PICK_MODULE); }
            @Override public void onSaveFile() { saveFile(); }
            @Override public void onGameRom() { gameRom(); }
            @Override public void onMigrate() { migrate(); }
            @Override public void onUninstall() { uninstallGame(); }
            @Override public void onMoveFromStandalone() { moveFromStandalone(); }
            @Override public void onExportSuiteBundle() { exportSuiteBundle(); }
            @Override public void onAchievements() {
                if (cfg.achievementsHandler != null) {
                    final File achFile = new File(gameFiles(), "saves/achievements.txt");
                    cfg.achievementsHandler.show(NtrLauncherActivity.this, achFile, false, NtrLauncherActivity.this::refresh);
                }
            }
            @Override public void onInstallUpdate() {
                UpdateCheck.install(NtrLauncherActivity.this, cfg, prefs());
            }
            @Override public void onReportBug() { BugReport.share(NtrLauncherActivity.this, cfg); }
            @Override public void onOpenGitHub() {
                startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/dguillot-gh/phantom-tracks")));
            }
            @Override public void onViewLog() { showLogDialog(); }
            @Override public void onImportTestState() { pick(PICK_TEST_STATE); }
            @Override public void onImportSavePack() { pick(PICK_SAVE_PACK); }
            @Override public void onLaunchTestState(File stateFile) {
                launchGame(new Intent(NtrLauncherActivity.this, cfg.gameActivityClass)
                        .putExtra("dev", true)
                        .putExtra("load_state", stateFile.getAbsolutePath()));
            }
            @Override public void onRefresh() { refresh(); }
        });
    }

    private void showLogDialog() {
        final File logFile = new File(gameFiles(), "log.txt");
        if (!logFile.isFile()) {
            look.dialog().setTitle("Log").setMessage("No log.txt recorded yet. Run the game first.")
                    .setPositiveButton("OK", null).show();
            return;
        }
        final StringBuilder sb = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new FileReader(logFile))) {
            final java.util.LinkedList<String> tail = new java.util.LinkedList<>();
            for (String line; (line = r.readLine()) != null;) {
                tail.add(line);
                if (tail.size() > 80) tail.removeFirst();
            }
            for (String line : tail) sb.append(line).append('\n');
        } catch (IOException e) {
            sb.append("Could not read log: ").append(e.getMessage());
        }
        look.dialog().setTitle("log.txt (last 80 lines)")
                .setMessage(sb.toString())
                .setPositiveButton("Share bug report", (d, w) -> BugReport.share(this, cfg))
                .setNegativeButton("Close", null).show();
    }

    private void saveFile() {
        final String when = save().isFile() ? "Last saved: " + new SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US)
                .format(new Date(save().lastModified())) : "No save yet (the game makes one when you save in it).";
        look.dialog().setTitle("Save file").setMessage(when + "\n\nImport a save from melonDS (.sav): the save "
                        + "already here is kept as a dated backup. Export copies the save out.")
                .setPositiveButton("Import\u2026", (d, w) -> pick(PICK_SAVE))
                .setNeutralButton("Export\u2026", (d, w) -> {
                    final Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType("application/octet-stream");
                    i.putExtra(Intent.EXTRA_TITLE, cfg.exportSaveName);
                    startActivityForResult(i, EXPORT_SAVE);
                })
                .setNegativeButton("Back", null).show();
    }

    private void gameRom() {
        final AlertDialog.Builder b = look.dialog().setTitle("Game ROM").setMessage("Ready: " + rom().getName() + " ("
                        + (rom().length() >> 20) + " MB)\n\nChoose the ROM again to replace it. Saves and save "
                        + "states stay." + (cfg.shell ? "\n\nGame module: " + (module().isFile()
                        ? (module().length() >> 20) + " MB, " + new SimpleDateFormat("yyyy-MM-dd HH:mm", Locale.US)
                        .format(new Date(module().lastModified())) : "none") + "." + optimisedText() : ""))
                .setPositiveButton("Choose ROM\u2026", (d, w) -> pick(PICK_ROM))
                .setNegativeButton("Back", null);
        if (cfg.shell) b.setNeutralButton("Rebuild game", (d, w) -> buildGame(false));
        b.show();
    }

    /** How the game was built, for the Game ROM dialog (GameOptimizer writes game/optimised.txt). */
    private String optimisedText() {
        if (!GameOptimizer.available(this)) return "";
        if (OptimizeService.running() && (!registry.isSuite() || cfg.gameId.equals(OptimizeService.activeGameId)))
            return "\n\nBuilding: " + OptimizeService.progress() + "%";
        final File done = new File(gameFiles(), "game/optimised.txt");
        if (done.isFile()) {
            try (BufferedReader r = new BufferedReader(new FileReader(done))) {
                return "\n\nBuilt with " + r.readLine();
            } catch (IOException ignored) {
                // (fall through)
            }
        }
        return module().isFile() ? "\n\nBuilt with the quick compiler (TinyCC)." : "";
    }

    /** When the resume state was written ("MM-DD HH:MM", from resume.txt). */
    private String resumeTime() {
        try (BufferedReader r = new BufferedReader(new FileReader(resume("txt")))) {
            final String line = r.readLine();
            if (line != null && !line.isEmpty()) return line.trim();
        } catch (IOException ignored) {
            // (no time: the file's date instead)
        }
        return new SimpleDateFormat("MM-dd HH:mm", Locale.US).format(new Date(resume("state").lastModified()));
    }

    private void pick(int request) {
        final Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, request);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        final Uri uri = data.getData();
        if (request == LauncherLook.REQUEST_BACKGROUND) {
            final String error = look.importBackground(uri);
            refresh();
            if (error != null) look.dialog().setMessage(error).setPositiveButton("OK", null).show();
            return;
        }
        // Large copies off the UI thread.
        new Thread(() -> {
            String message;
            try {
                if (request == PICK_OLD_ROM) message = importOldRom(uri);
                else if (request == PICK_ROM) message = importRom(uri);
                else if (request == PICK_MODULE) message = importModule(uri);
                else if (request == PICK_SAVE) message = importSave(uri);
                else if (request == EXPORT_SUITE_BUNDLE) {
                    try (OutputStream out = getContentResolver().openOutputStream(uri)) {
                        if (out == null) throw new IOException("cannot write bundle");
                        final int n = SuiteImporter.exportBundle(gameFiles(), prefsXmlFile(), out);
                        message = "Exported " + n + " files for Phantom Tracks (ROM excluded).";
                    }
                } else if (request == IMPORT_SUITE_BUNDLE) {
                    try (InputStream in = getContentResolver().openInputStream(uri)) {
                        if (in == null) throw new IOException("cannot open bundle");
                        final SuiteImporter.ImportResult res = SuiteImporter.importBundle(in, gameFiles(), prefsXmlFile());
                        message = res.message;
                    }
                } else if (request == PICK_TEST_STATE) {
                    message = importTestState(uri);
                } else if (request == PICK_SAVE_PACK) {
                    message = importSavePack(uri);
                } else message = exportSave(uri);
            } catch (IOException e) {
                message = "That did not work: " + e.getMessage();
            }
            if (request == PICK_OLD_ROM && message == null) {  // (that ROM: build it, then open the slot)
                final Migrate.Foreign f = migrating;
                runOnUiThread(() -> migrateSlot(f));
                return;
            }
            final String m = message;
            final boolean build = cfg.shell && request == PICK_ROM && m.startsWith("Game ROM ready");
            runOnUiThread(() -> {
                refresh();
                if (build) buildGame(false);  // (a new ROM needs its own game)
                else new AlertDialog.Builder(this).setMessage(m).setPositiveButton("OK", null).show();
            });
        }).start();
    }

    /**
     * Shell APK: builds files/game/<moduleLibName> from the ROM on the phone, with a progress bar. With the phone
     * clang in the APK (GameOptimizer.available), OptimizeService builds it with clang (a notification shows the
     * progress too, and the build carries on outside the app; TinyCC is its fallback); else TinyCC here (GameBuilder).
     */
    private void buildGame(boolean afterUpdate) {
        if (building) return;
        building = true;
        final boolean clang = GameOptimizer.available(this);
        final String title = afterUpdate ? "Updating " + cfg.shortTitle : "Building " + cfg.shortTitle;
        final String tag = clang ? "Clang -O2" : "TinyCC";
        final String footer = clang
                ? "Built once on this device for best speed. You can leave the app: the notification tracks progress."
                : "Built once on this device. Your saves and settings are preserved.";
        final LauncherLook.BuildDialog bd = look.showBuildDialog(title, tag, footer, cfg.accentColor);
        final long start = System.currentTimeMillis();
        final boolean attach = clang && OptimizeService.running();  // (back in the app during a build: show it)
        if (!attach) {
            //noinspection ResultOfMethodCallIgnored
            module().delete();
            //noinspection ResultOfMethodCallIgnored
            new File(gameFiles(), "game/optimised.txt").delete();
        }
        if (clang && !attach) {
            if (Build.VERSION.SDK_INT >= 33) requestPermissions(new String[] {"android.permission.POST_NOTIFICATIONS"}, 3);
            OptimizeService.start(this, cfg);
        }
        final Runnable tick = new Runnable() {
            @Override
            public void run() {
                if (!bd.isShowing()) return;
                if (clang && !OptimizeService.running()) {
                    finishBuild(bd.dialog, OptimizeService.result == null || OptimizeService.result.isEmpty() ? null
                            : OptimizeService.result, OptimizeService.millis);
                    return;
                }
                final int p = clang ? OptimizeService.progress() : GameBuilder.progressSafe();
                final long secs = (System.currentTimeMillis() - start) / 1000;
                final String label = clang ? OptimizeService.stage
                        : (p < 20 ? "Recompiling your ROM\u2026"
                        : p < 95 ? "Compiling C modules\u2026" : "Linking game module\u2026");
                final int stageIdx = (label.startsWith("Recompil") || p < 20) ? 0 : (p < 95 ? 1 : 2);
                bd.update(stageIdx, label, p, secs);
                getWindow().getDecorView().postDelayed(this, 180);
            }
        };
        tick.run();
        if (clang) return;
        new Thread(() -> {
            final String error = GameBuilder.run(this, cfg, rom(), module(), true);
            if (error == null) GameBuilder.stamp(this, cfg);
            final long ms = System.currentTimeMillis() - start;
            BugReport.buildLog(this, cfg, "TinyCC build " + (error == null ? "done" : "failed: " + error) + " in " + ms + " ms");
            runOnUiThread(() -> finishBuild(bd.dialog, error, ms));
        }).start();
    }

    private File prefsXmlFile() {
        return new File(getApplicationInfo().dataDir + "/shared_prefs", cfg.prefsName + ".xml");
    }

    private void exportSuiteBundle() {
        final Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("application/zip");
        i.putExtra(Intent.EXTRA_TITLE, cfg.gameId.isEmpty() ? "phantom-tracks-saves.zip" : cfg.gameId + "-saves.zip");
        startActivityForResult(i, EXPORT_SUITE_BUNDLE);
    }

    private void moveFromStandalone() {
        final String authority = SuiteImporter.findLegacyAuthority(this, cfg.legacyPackages);
        if (authority != null) {
            new Thread(() -> {
                final SuiteImporter.ImportResult res = SuiteImporter.importFromProvider(
                        this, authority, gameFiles(), prefsXmlFile());
                runOnUiThread(() -> {
                    refresh();
                    if (res.ok) {
                        look.dialog().setTitle("Migration complete").setMessage(res.message)
                                .setPositiveButton("OK", null).show();
                    } else if (res.keyMismatch) {
                        promptImportBundle("Your standalone " + cfg.shortTitle
                                + " app uses a different signing key. In the standalone app, tap \"Move to suite\" "
                                + "to save a .zip bundle, then import it here.");
                    } else {
                        look.dialog().setTitle("Migration").setMessage(res.message)
                                .setPositiveButton("OK", null).show();
                    }
                });
            }).start();
            return;
        }
        promptImportBundle("No standalone " + cfg.shortTitle + " app was detected on this device. "
                + "If you exported a save bundle (.zip) from it, you can import it here.");
    }

    private void promptImportBundle(String message) {
        look.dialog().setTitle("Move from standalone app")
                .setMessage(message)
                .setPositiveButton("Import .zip bundle\u2026", (d, w) -> {
                    final Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                    i.addCategory(Intent.CATEGORY_OPENABLE);
                    i.setType("*/*");
                    startActivityForResult(i, IMPORT_SUITE_BUNDLE);
                })
                .setNegativeButton("Cancel", null).show();
    }

    private void uninstallGame() {
        final android.widget.CheckBox deleteSaves = new android.widget.CheckBox(this);
        deleteSaves.setText("Also delete saves and save states");
        deleteSaves.setChecked(false);
        final int pad = look.dp(16);
        deleteSaves.setPadding(pad, pad / 2, pad, 0);
        look.dialog().setTitle("Uninstall " + cfg.shortTitle)
                .setMessage("Removes the ROM and built game module for " + cfg.shortTitle
                        + ". Saves and save states are kept unless checked below.")
                .setView(deleteSaves)
                .setPositiveButton("Uninstall", (d, w) -> {
                    final File gf = gameFiles();
                    GameBuilder.deleteTree(new File(gf, "rom"));
                    GameBuilder.deleteTree(new File(gf, "game"));
                    GameBuilder.deleteTree(new File(gf, "opt"));
                    GameBuilder.deleteTree(new File(gf, "migrate"));
                    if (deleteSaves.isChecked()) {
                        GameBuilder.deleteTree(new File(gf, "saves"));
                        GameBuilder.deleteTree(new File(gf, "states"));
                    }
                    refresh();
                })
                .setNegativeButton("Cancel", null).show();
    }

    // ---- Migrate (Migrate.java): a save state made with another ROM of the game ----

    private Migrate.Foreign migrating;  // the slot being migrated while the player selects its ROM
    private boolean migrationReady;     // its build is done and "Open slot" is asked (onResume keeps the build)

    private void migrate() {
        final java.util.List<Migrate.Foreign> states = Migrate.foreign(gameFiles(), rom());
        if (states.isEmpty()) return;
        final String[] items = new String[states.size()];
        for (int i = 0; i < items.length; i++) items[i] = "Slot " + states.get(i).slot + " (" + states.get(i).when + ")";
        look.dialog().setTitle("Migrate a save state")
                .setItems(items, (d, which) -> migrateSlot(states.get(which)))
                .setNegativeButton("Back", null).show();
    }

    private void migrateSlot(Migrate.Foreign f) {
        final File old = Migrate.romFor(gameFiles(), f.id, rom());
        if (old != null) {
            buildMigration(f, old);
            return;
        }
        migrating = f;
        look.dialog().setTitle("Slot " + f.slot)
                .setMessage("Select the ROM slot " + f.slot + " was made with (for example " + cfg.migrateRomExample
                        + "). A copy is kept for next time.")
                .setPositiveButton("Select ROM\u2026", (d, w) -> pick(PICK_OLD_ROM))
                .setNegativeButton("Back", null).show();
    }

    /** The ROM a migrating state was made with: kept in rom/previous/ when it is that one. Null when done. */
    private String importOldRom(Uri uri) throws IOException {
        final Migrate.Foreign f = migrating;
        if (f == null) return "Pick the save state again.";
        final File dir = Migrate.previousDir(gameFiles()), tmp = new File(dir, "picked.tmp");
        //noinspection ResultOfMethodCallIgnored
        dir.mkdirs();
        final String sha1 = copy(uri, tmp);
        if (Migrate.romId(tmp) != f.id) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return "That is not the ROM slot " + f.slot + " was made with.";
        }
        if (!tmp.renameTo(new File(dir, sha1 + ".nds"))) throw new IOException("cannot keep that ROM");
        return null;
    }

    /** Builds `old` beside the game (files/migrate/, the quick build), then opens the slot with it. */
    private void buildMigration(Migrate.Foreign f, File old) {
        if (!Migrate.gameCode(old).equals(Migrate.gameCode(rom()))) {
            look.dialog().setMessage("Slot " + f.slot + " is from another region (" + Migrate.gameCode(old) + ", your ROM is "
                    + Migrate.gameCode(rom()) + "): its save would not be yours.").setPositiveButton("OK", null).show();
            return;
        }
        if (building) return;
        building = true;
        final LauncherLook.BuildDialog bd = look.showBuildDialog(
                "Building slot " + f.slot + " ROM", "TinyCC",
                "Temporary quick build for save-state migration.", cfg.accentColor);
        final long start = System.currentTimeMillis();
        final Runnable tick = new Runnable() {
            @Override
            public void run() {
                if (!bd.isShowing()) return;
                final int p = GameBuilder.progressSafe();
                final long secs = (System.currentTimeMillis() - start) / 1000;
                final String label = p < 20 ? "Recompiling your ROM\u2026"
                        : p < 95 ? "Compiling (quick build)\u2026" : "Linking game module\u2026";
                final int stageIdx = p < 20 ? 0 : (p < 95 ? 1 : 2);
                bd.update(stageIdx, label, p, secs);
                getWindow().getDecorView().postDelayed(this, 180);
            }
        };
        tick.run();
        new Thread(() -> {
            final File module = Migrate.module(gameFiles(), cfg);
            GameBuilder.deleteTree(module.getParentFile());
            //noinspection ResultOfMethodCallIgnored
            module.getParentFile().mkdirs();
            final String error = GameBuilder.run(this, cfg, old, module, true);
            runOnUiThread(() -> {
                building = false;
                bd.dismiss();
                if (error != null) {
                    look.dialog().setMessage(error).setPositiveButton("OK", null).show();
                    return;
                }
                // Continue's state carries the save it was made with: set aside, so it can't bring that save back.
                final String aside = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
                for (String ext : new String[] {"state", "png", "txt", "hdtext"}) {
                    final File r = resume(ext);
                    //noinspection ResultOfMethodCallIgnored
                    if (r.isFile()) r.renameTo(new File(r.getPath() + ".bak-" + aside));
                }
                migrationReady = true;
                look.dialog().setTitle("Slot " + f.slot)
                        .setOnDismissListener(d -> migrationReady = false)
                        .setMessage("The game now opens at slot " + f.slot + " with that ROM (a quick build: it may run "
                                + "slower). Save in the game (Menu, Save), then quit. Your save file then has that "
                                + "progress, for your current ROM: load it with Start game.")
                        .setPositiveButton("Open slot " + f.slot, (d, w) -> launchGame(
                                new Intent(this, cfg.gameActivityClass).putExtra(NtrGameActivity.EXTRA_MIGRATE_SLOT, f.slot)
                                        .putExtra(NtrGameActivity.EXTRA_MIGRATE_ROM, old.getAbsolutePath())))
                        .setNegativeButton("Back", null).show();
                refresh();
            });
        }).start();
    }

    private void finishBuild(AlertDialog dialog, String error, long ms) {
        building = false;
        dialog.dismiss();
        refresh();
        new AlertDialog.Builder(this).setMessage(error == null
                        ? "The game is ready (built in " + (ms / 1000) + " s). Press Start game."
                        : error.startsWith("Built") ? error + "\n\nThe game is ready. Press Start game." : error)
                .setPositiveButton("OK", null)
                .setNeutralButton(error != null && !error.startsWith("Built") ? "Report a bug" : null,
                        (d, w) -> BugReport.share(this, cfg))
                .show();
    }

    /** A shell APK's game: an arm64 ELF shared library. Which ROM it was built from is checked when the game starts. */
    private String importModule(Uri uri) throws IOException {
        final File dest = module(), tmp = new File(dest.getPath() + ".tmp");
        //noinspection ResultOfMethodCallIgnored
        dest.getParentFile().mkdirs();
        copy(uri, tmp);
        final byte[] h = new byte[20];
        try (InputStream in = new FileInputStream(tmp)) {
            if (in.read(h) != h.length) h[0] = 0;
        }
        // ELF magic, 64-bit (EI_CLASS 2), little-endian, shared object (e_type 3), AArch64 (e_machine 183).
        if (!(h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F' && h[4] == 2 && h[5] == 1 && h[16] == 3
                && (h[18] & 0xff) == 183 && h[19] == 0)) {
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return "That file is not a game module: choose the " + cfg.moduleLibName + " the PC build made for Android (arm64).";
        }
        if (dest.exists() && !dest.delete()) throw new IOException("cannot replace the game module");
        if (!tmp.renameTo(dest)) throw new IOException("cannot store the game module");
        GameBuilder.stamp(this, cfg);
        return "Game module ready (" + (dest.length() >> 20) + " MB). Press Start game.";
    }

    /** Dev saves > Import .zip: copied to the cache, then read by the builder library (save_pack.cpp, as on PC);
     *  the saves land in files/games/<ph|st>/dev/saves for the Dev menu's Story saves. */
    private String importSavePack(Uri uri) throws IOException {
        // (the pack holds both games: it needs the suite's files/games/<ph|st>; a single-game app has no such folder)
        if (!GameRegistry.of(this).isSuite()) return "Dev saves: import them in the Phantom Tracks app.";
        final File zip = new File(getCacheDir(), "savepack.zip");
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(zip)) {
            if (in == null) throw new IOException("cannot open the .zip");
            final byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        try {
            return GameBuilder.importSavePack(cfg, zip, gameFiles().getParentFile());
        } finally {
            //noinspection ResultOfMethodCallIgnored
            zip.delete();
        }
    }

    private String importTestState(Uri uri) throws IOException {
        final File dir = new File(gameFiles(), "teststates");
        if (!dir.exists() && !dir.mkdirs()) throw new IOException("cannot create teststates folder");
        String name = "imported-" + new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date()) + ".state";
        try (android.database.Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                final int idx = c.getColumnIndex(android.provider.OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) {
                    final String dn = c.getString(idx);
                    if (dn != null && !dn.isEmpty()) {
                        name = dn.endsWith(".state") ? dn : (dn + ".state");
                    }
                }
            }
        }
        final File dst = new File(dir, name);
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(dst)) {
            if (in == null) throw new IOException("cannot open state");
            final byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        return "Imported test state: " + dst.getName();
    }

    private String importRom(Uri uri) throws IOException {
        final File dest = rom(), tmp = new File(dest.getPath() + ".tmp");
        //noinspection ResultOfMethodCallIgnored
        dest.getParentFile().mkdirs();
        final String sha1 = copy(uri, tmp);
        if (cfg.isSupportedRom(sha1)) {
            if (dest.isFile()) Migrate.keepPrevious(gameFiles(), dest, sha1);  // (for Migrate)
            if (dest.exists() && !dest.delete()) throw new IOException("cannot replace the ROM");
            if (!tmp.renameTo(dest)) throw new IOException("cannot store the ROM");
            return "Game ROM ready. Press Play.";
        }
        //noinspection ResultOfMethodCallIgnored
        tmp.delete();
        return cfg.unsupportedRomMessage(sha1);
    }

    private String importSave(Uri uri) throws IOException {
        final File dest = save(), tmp = new File(dest.getPath() + ".tmp");
        //noinspection ResultOfMethodCallIgnored
        dest.getParentFile().mkdirs();
        copy(uri, tmp);
        if (tmp.length() != cfg.saveSize) {
            final long n = tmp.length();
            //noinspection ResultOfMethodCallIgnored
            tmp.delete();
            return "That save is " + n + " bytes; a " + cfg.shortTitle + " save is " + cfg.saveSize + " bytes (melonDS's .sav).";
        }
        if (dest.isFile()) {
            final String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
            if (!dest.renameTo(new File(dest.getPath() + ".bak-" + stamp))) throw new IOException("cannot back up the old save");
        }
        if (!tmp.renameTo(dest)) throw new IOException("cannot store the save");
        // Continue's state carries the save it was made with: set it aside, or it would bring the old save back.
        final String aside = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
        for (String ext : new String[] {"state", "png", "txt", "hdtext"}) {
            final File f = resume(ext);
            //noinspection ResultOfMethodCallIgnored
            if (f.isFile()) f.renameTo(new File(f.getPath() + ".bak-" + aside));
        }
        return "Save imported (the previous one, if any, is kept as a backup).";
    }

    private String exportSave(Uri uri) throws IOException {
        if (!save().isFile()) return "There is no save yet.";
        try (InputStream in = new FileInputStream(save()); OutputStream out = getContentResolver().openOutputStream(uri)) {
            if (out == null) throw new IOException("cannot write there");
            final byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        return "Save exported.";
    }

    /** Copies a picked file to `to` and returns its SHA-1 (lowercase hex). */
    private String copy(Uri uri, File to) throws IOException {
        try (InputStream in = getContentResolver().openInputStream(uri); OutputStream out = new FileOutputStream(to)) {
            if (in == null) throw new IOException("cannot open the file");
            final MessageDigest sha = MessageDigest.getInstance("SHA-1");
            final byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
                sha.update(buf, 0, n);
            }
            final StringBuilder hex = new StringBuilder();
            for (byte b : sha.digest()) hex.append(String.format(Locale.US, "%02x", b));
            return hex.toString();
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
    }
}
