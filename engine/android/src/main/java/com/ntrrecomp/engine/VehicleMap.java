package com.ntrrecomp.engine;

/**
 * The phone's side of the vehicles' own controls (frontend/src/vehicle_binds.cpp is the engine's): the controller
 * button (and the PC's key, kept as it is) each of a vehicle's actions is while the player drives it - Spirit
 * Tracks's train ("train_map"), Phantom Hourglass's ship ("boat_map"); the same text as settings.ini on PC, handed to
 * the game with NativeInput.nativeSetVehicleMap. Apart from the On foot map (PadMap): while the vehicle runs its
 * buttons are its actions. A rebind swaps with the action that had the button, so nothing is lost.
 */
final class VehicleMap {
    static final int TRAIN = 0, BOAT = 1;  // (ntr::VehicleSet)
    // label, default controller button, default key (scancode)
    private static final String[][] TRAIN_ACTIONS = {
            {"Speed up", "up", "82"}, {"Slow down / reverse", "down", "81"}, {"Switch track left", "left", "80"},
            {"Switch track right", "right", "79"}, {"Whistle", "west", "44"}};
    private static final String[][] BOAT_ACTIONS = {
            {"Go", "up", "82"}, {"Stop", "down", "81"}, {"Jump", "west", "44"}, {"Fire the cannon (at the sight)", "south", "9"},
            {"Sea chart (draw a route)", "north", "21"}};

    final int set;
    final String[] pad;
    final String[] key;

    private VehicleMap(int set) {
        this.set = set;
        final String[][] a = actions(set);
        pad = new String[a.length];
        key = new String[a.length];
        reset();
    }

    private static String[][] actions(int set) {
        return set == TRAIN ? TRAIN_ACTIONS : BOAT_ACTIONS;
    }

    static String pref(int set) {
        return set == TRAIN ? "train_map" : "boat_map";
    }

    int count() {
        return pad.length;
    }

    String label(int action) {
        return actions(set)[action][0];
    }

    static VehicleMap parse(int set, String text) {
        final VehicleMap m = new VehicleMap(set);
        if (text == null) return m;
        final String[] p = m.pad.clone(), k = m.key.clone();
        final String[] items = text.split(",");
        for (int i = 0; i < items.length && i < p.length; i++) {
            final String[] pk = items[i].trim().split(":");
            if (pk.length != 2) continue;  // (an older map of DS buttons: the default)
            if (pk[0].equals("none") || !PadMap.label(pk[0]).equals("(none)")) p[i] = pk[0];
            if (pk[1].matches("\\d{1,3}")) k[i] = pk[1];
        }
        for (int i = 0; i < p.length; i++)  // (one button twice: edited by hand; keep the default)
            for (int j = i + 1; j < p.length; j++)
                if ((!p[i].equals("none") && p[i].equals(p[j])) || (!k[i].equals("0") && k[i].equals(k[j]))) return m;
        System.arraycopy(p, 0, m.pad, 0, p.length);
        System.arraycopy(k, 0, m.key, 0, k.length);
        return m;
    }

    @Override
    public String toString() {
        final StringBuilder b = new StringBuilder();
        for (int i = 0; i < pad.length; i++) {
            if (i > 0) b.append(',');
            b.append(pad[i]).append(':').append(key[i]);
        }
        return b.toString();
    }

    /** The action's controller button (PadMap's ids); another action that had it gets this one's old one. */
    void bind(int action, String id) {
        for (int i = 0; i < pad.length; i++)
            if (i != action && pad[i].equals(id)) pad[i] = pad[action];
        pad[action] = id;
    }

    void reset() {
        final String[][] a = actions(set);
        for (int i = 0; i < a.length; i++) {
            pad[i] = a[i][1];
            key[i] = a[i][2];
        }
    }
}
