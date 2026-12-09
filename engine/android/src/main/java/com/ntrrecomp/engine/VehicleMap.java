package com.ntrrecomp.engine;

import java.util.Locale;

/**
 * The phone's side of the vehicles' buttons (frontend/src/vehicle_binds.cpp is the engine's): which DS button each of
 * a vehicle's actions is while the player drives it, kept as "train_map" / "boat_map" (the same text as settings.ini
 * on PC) and handed to the game with NativeInput.nativeSetVehicleMap. A DS button is whatever controller button the
 * pad editor gives it (PadMap). A rebind swaps with the action that had the DS button, so nothing is lost.
 */
final class VehicleMap {
    static final int TRAIN = 0, BOAT = 1;  // (ntr::VehicleSet)
    private static final String[][] TRAIN_ACTIONS = {
            {"Speed up", "up"}, {"Slow down / reverse", "down"}, {"Switch track left", "left"},
            {"Switch track right", "right"}, {"Whistle", "x"}};
    private static final String[][] BOAT_ACTIONS = {{"Go", "up"}, {"Stop", "down"}, {"Jump", "b"}};

    final int set;
    final String[] ds;

    private VehicleMap(int set) {
        this.set = set;
        final String[][] a = actions(set);
        ds = new String[a.length];
        for (int i = 0; i < a.length; i++) ds[i] = a[i][1];
    }

    private static String[][] actions(int set) {
        return set == TRAIN ? TRAIN_ACTIONS : BOAT_ACTIONS;
    }

    static String pref(int set) {
        return set == TRAIN ? "train_map" : "boat_map";
    }

    int count() {
        return ds.length;
    }

    String label(int action) {
        return actions(set)[action][0];
    }

    /** The DS button's index (PadMap.DS_NAMES), -1 for none. */
    int dsIndex(int action) {
        return dsIndexOf(ds[action]);
    }

    static int dsIndexOf(String id) {
        for (int i = 0; i < PadMap.DS_NAMES.length; i++)
            if (PadMap.DS_NAMES[i].toLowerCase(Locale.US).equals(id)) return i;
        return -1;
    }

    static VehicleMap parse(int set, String text) {
        final VehicleMap m = new VehicleMap(set);
        if (text == null) return m;
        final String[] parsed = m.ds.clone();
        final String[] items = text.split(",");
        for (int i = 0; i < items.length && i < parsed.length; i++) {
            final String id = items[i].trim().toLowerCase(Locale.US);
            if (id.equals("none") || dsIndexOf(id) >= 0) parsed[i] = id;
        }
        for (int i = 0; i < parsed.length; i++)  // (one DS button twice: edited by hand; keep the default)
            for (int j = i + 1; j < parsed.length; j++)
                if (!parsed[i].equals("none") && parsed[i].equals(parsed[j])) return m;
        System.arraycopy(parsed, 0, m.ds, 0, parsed.length);
        return m;
    }

    @Override
    public String toString() {
        return String.join(",", ds);
    }

    void bind(int action, int dsIndex) {
        final String id = PadMap.DS_NAMES[dsIndex].toLowerCase(Locale.US);
        for (int i = 0; i < ds.length; i++)
            if (i != action && ds[i].equals(id)) ds[i] = ds[action];
        ds[action] = id;
    }

    void reset() {
        final String[][] a = actions(set);
        for (int i = 0; i < a.length; i++) ds[i] = a[i][1];
    }
}
