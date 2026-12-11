package com.ntrrecomp.engine;

import android.content.Context;
import android.content.SharedPreferences;

import java.util.List;

/**
 * Scoped settings storage on Android: mirrors PC suite_settings.hpp.
 * Scope 0 = "All games (shared)" stored in "suite_shared_pad" and propagated to games that did not override
 * the previous shared value. Scope 1..N = specific game's SharedPreferences (cfg.prefsName).
 */
final class ScopedPrefs {
    static final String SHARED_PREFS = "suite_shared_pad";
    static final String PREF_UPDATE_AUTO = "update_auto";

    private ScopedPrefs() {}

    static SharedPreferences prefsForScope(Context ctx, GameRegistry registry, int scope) {
        if (scope <= 0) return ctx.getSharedPreferences(SHARED_PREFS, Context.MODE_PRIVATE);
        final List<GameConfig> games = registry.games();
        final int idx = Math.max(0, Math.min(games.size() - 1, scope - 1));
        return ctx.getSharedPreferences(games.get(idx).prefsName, Context.MODE_PRIVATE);
    }

    static void putBoolean(Context ctx, GameRegistry registry, int scope, String key, boolean val) {
        if (scope <= 0) {
            final SharedPreferences sh = ctx.getSharedPreferences(SHARED_PREFS, Context.MODE_PRIVATE);
            final boolean hadOld = sh.contains(key);
            final boolean oldVal = sh.getBoolean(key, val);
            sh.edit().putBoolean(key, val).apply();
            for (GameConfig g : registry.games()) {
                final SharedPreferences gp = ctx.getSharedPreferences(g.prefsName, Context.MODE_PRIVATE);
                if (!gp.contains(key) || (hadOld && gp.getBoolean(key, !oldVal) == oldVal)) {
                    gp.edit().putBoolean(key, val).apply();
                }
            }
            return;
        }
        prefsForScope(ctx, registry, scope).edit().putBoolean(key, val).apply();
    }

    static void putInt(Context ctx, GameRegistry registry, int scope, String key, int val) {
        if (scope <= 0) {
            final SharedPreferences sh = ctx.getSharedPreferences(SHARED_PREFS, Context.MODE_PRIVATE);
            final boolean hadOld = sh.contains(key);
            final int oldVal = sh.getInt(key, val);
            sh.edit().putInt(key, val).apply();
            for (GameConfig g : registry.games()) {
                final SharedPreferences gp = ctx.getSharedPreferences(g.prefsName, Context.MODE_PRIVATE);
                if (!gp.contains(key) || (hadOld && gp.getInt(key, oldVal - 1) == oldVal)) {
                    gp.edit().putInt(key, val).apply();
                }
            }
            return;
        }
        prefsForScope(ctx, registry, scope).edit().putInt(key, val).apply();
    }

    static void putString(Context ctx, GameRegistry registry, int scope, String key, String val) {
        if (scope <= 0) {
            final SharedPreferences sh = ctx.getSharedPreferences(SHARED_PREFS, Context.MODE_PRIVATE);
            final boolean hadOld = sh.contains(key);
            final String oldVal = sh.getString(key, null);
            sh.edit().putString(key, val).apply();
            for (GameConfig g : registry.games()) {
                final SharedPreferences gp = ctx.getSharedPreferences(g.prefsName, Context.MODE_PRIVATE);
                if (!gp.contains(key) || (hadOld && oldVal != null && oldVal.equals(gp.getString(key, null)))) {
                    gp.edit().putString(key, val).apply();
                }
            }
            return;
        }
        prefsForScope(ctx, registry, scope).edit().putString(key, val).apply();
    }

    /** A setting every game shares whatever the scope (the On foot controller map): the shared store and each game's. */
    static void putEveryGame(Context ctx, GameRegistry registry, String key, String val) {
        ctx.getSharedPreferences(SHARED_PREFS, Context.MODE_PRIVATE).edit().putString(key, val).apply();
        for (GameConfig g : registry.games())
            ctx.getSharedPreferences(g.prefsName, Context.MODE_PRIVATE).edit().putString(key, val).apply();
    }

    static void restoreCategoryDefaults(Context ctx, GameRegistry registry, int scope, int category,
                                        boolean gpuDefault) {
        final SharedPreferences sh = ctx.getSharedPreferences(SHARED_PREFS, Context.MODE_PRIVATE);
        if (category == 0) { // Display
            if (scope <= 0) {
                putInt(ctx, registry, 0, "screen", 0);
                putBoolean(ctx, registry, 0, "portrait", false);
                putBoolean(ctx, registry, 0, "stretch", false);
                putBoolean(ctx, registry, 0, "fps", false);
                putBoolean(ctx, registry, 0, "subtitles", false);
                putBoolean(ctx, registry, 0, "hd_text", false);
            } else {
                final SharedPreferences.Editor e = prefsForScope(ctx, registry, scope).edit();
                e.putInt("screen", sh.getInt("screen", 0));
                e.putBoolean("portrait", sh.getBoolean("portrait", false));
                e.putBoolean("stretch", sh.getBoolean("stretch", false));
                e.putBoolean("fps", sh.getBoolean("fps", false));
                e.putBoolean("subtitles", sh.getBoolean("subtitles", false));
                e.putBoolean("hd_text", sh.getBoolean("hd_text", false));
                e.apply();
            }
        } else if (category == 1) { // Graphics
            if (scope <= 0) {
                putBoolean(ctx, registry, 0, "gpu", gpuDefault);
                putBoolean(ctx, registry, 0, "compute", true);
                putInt(ctx, registry, 0, "scale", 2);
                putInt(ctx, registry, 0, "textures", 0);
                putBoolean(ctx, registry, 0, "smooth", false);
                putInt(ctx, registry, 0, "fixes", 0);
                putBoolean(ctx, registry, 0, "wide", false);
                putInt(ctx, registry, 0, "wide_mode", 1);
                putBoolean(ctx, registry, 0, "interpolate", false);
            } else {
                final SharedPreferences.Editor e = prefsForScope(ctx, registry, scope).edit();
                e.putBoolean("gpu", sh.getBoolean("gpu", gpuDefault));
                e.putBoolean("compute", sh.getBoolean("compute", true));
                e.putInt("scale", sh.getInt("scale", 2));
                e.putInt("textures", sh.getInt("textures", 0));
                e.putBoolean("smooth", sh.getBoolean("smooth", false));
                e.putInt("fixes", sh.getInt("fixes", 0));
                e.putBoolean("wide", sh.getBoolean("wide", false));
                e.putInt("wide_mode", sh.getInt("wide_mode", 1));
                e.putBoolean("interpolate", sh.getBoolean("interpolate", false));
                e.apply();
            }
        } else if (category == 2) { // Controls
            final String defPad = PadMap.parse(null).toString();
            if (scope <= 0) {
                putInt(ctx, registry, 0, "pad_mode", 0);
                putBoolean(ctx, registry, 0, "pad_play", true);
                putBoolean(ctx, registry, 0, "stick_mode", false);
                putString(ctx, registry, 0, PadMap.PREF, defPad);
            } else {
                final SharedPreferences.Editor e = prefsForScope(ctx, registry, scope).edit();
                e.putInt("pad_mode", sh.getInt("pad_mode", 0));
                e.putBoolean("pad_play", sh.getBoolean("pad_play", true));
                e.putBoolean("stick_mode", sh.getBoolean("stick_mode", false));
                e.putString(PadMap.PREF, sh.getString(PadMap.PREF, defPad));
                e.apply();
            }
        } else if (category == 3) { // Game
            if (scope <= 0) {
                putString(ctx, registry, 0, "language", "auto");
            } else {
                prefsForScope(ctx, registry, scope).edit()
                        .putString("language", sh.getString("language", "auto")).apply();
            }
        } else if (category == 4) { // Launcher
            sh.edit().putBoolean(UpdateCheck.PREF_ON, true).apply();
            for (GameConfig g : registry.games()) {
                ctx.getSharedPreferences(g.prefsName, Context.MODE_PRIVATE).edit()
                        .putBoolean(UpdateCheck.PREF_ON, true).apply();
            }
        } else if (category == 6) { // Advanced
            if (scope <= 0) {
                putBoolean(ctx, registry, 0, "dev", false);
                putBoolean(ctx, registry, 0, "perf_log", false);
            } else {
                final SharedPreferences.Editor e = prefsForScope(ctx, registry, scope).edit();
                e.putBoolean("dev", sh.getBoolean("dev", false));
                e.putBoolean("perf_log", sh.getBoolean("perf_log", false));
                e.apply();
            }
        }
    }
}
