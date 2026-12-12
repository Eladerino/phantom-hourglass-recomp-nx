package com.ntrrecomp.engine;

import org.junit.Test;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import static org.junit.Assert.*;

/**
 * The phone menu's rows (MenuRows) against the PC menu's (engine/tests/menu_manifest.txt, written by the PC's
 * test_menu): every PC row is on the phone in the same tab, with the same label and in the same order, unless
 * MenuRows.PC_ONLY says why not; every phone-only row says it is one; GameMenu asks only for rows that exist.
 */
public class MenuRowsTest {
    private static final class PcRow {
        final String game, tab, page, key, kind, label;

        PcRow(String line) {
            final String[] f = line.split(" ", 6);
            game = f[0];
            tab = f[1];
            page = f[2];
            key = f[3];
            kind = f[4];
            label = f.length > 5 ? f[5] : "";
        }
    }

    /** The repository's file, found upward from where the test runs (the module's folder, or the repository's). */
    private static File repoFile(String rel) {
        for (File dir = new File("").getAbsoluteFile(); dir != null; dir = dir.getParentFile()) {
            final File f = new File(dir, rel);
            if (f.isFile()) return f;
        }
        throw new AssertionError("not found above the working folder: " + rel);
    }

    private static List<PcRow> manifest() throws IOException {
        final List<PcRow> out = new ArrayList<>();
        for (String line : Files.readAllLines(repoFile("engine/tests/menu_manifest.txt").toPath(), StandardCharsets.UTF_8))
            if (!line.isEmpty() && !line.startsWith("#")) out.add(new PcRow(line));
        assertTrue("the manifest has rows", out.size() > 50);
        return out;
    }

    private static int tabIndex(String name) {
        for (int i = 0; i < MenuRows.TABS.length; i++)
            if (MenuRows.TABS[i].equals(name)) return i;
        throw new AssertionError("unknown tab " + name);
    }

    @Test
    public void tabsAreThePcs() throws IOException {
        final Set<String> pcTabs = new HashSet<>();
        for (PcRow r : manifest()) pcTabs.add(r.tab);
        for (String t : pcTabs) tabIndex(t);  // (each PC tab is a phone tab)
        assertEquals("GAME", MenuRows.TABS[MenuRows.GAME]);
        assertEquals("INFO", MenuRows.TABS[MenuRows.INFO]);
        assertEquals(MenuRows.TABS.length, MenuRows.TAB_INTROS.length);
    }

    @Test
    public void everyPcRowIsOnThePhoneOrSaysWhyNot() throws IOException {
        for (PcRow pc : manifest()) {
            final String reason = MenuRows.pcOnlyReason(pc.key);
            MenuRows.Row phone = null;
            for (MenuRows.Row r : MenuRows.all())
                if (r.key.equals(pc.key)) phone = r;
            if (reason != null) {
                assertNull(pc.key + " is PC only, yet on the phone", phone);
                continue;
            }
            assertNotNull("PC row " + pc.key + " (" + pc.label + ") is not on the phone, and PC_ONLY says nothing", phone);
            assertFalse(pc.key + ": a PC row is not phone-only", phone.phoneOnly);
            assertEquals(pc.key + ": tab", tabIndex(pc.tab), phone.tab);
            assertEquals(pc.key + ": page", pc.page.equals("pad") ? MenuRows.PAD : MenuRows.MAIN, phone.page);
            // (the developer rows' labels follow the moment: "Dev states (2 in dev_states/)")
            if (!pc.key.startsWith("dev.")) assertEquals(pc.key + ": label", pc.label, phone.label);
            final boolean ph = pc.game.equals("ph");
            assertTrue(pc.key + ": in " + pc.game, phone.inGame(ph, !ph));
        }
    }

    @Test
    public void sharedRowsKeepThePcsOrder() throws IOException {
        for (String game : new String[] {"ph", "st"}) {
            final boolean ph = game.equals("ph");
            final Map<String, Integer> pcOrder = new HashMap<>();
            int i = 0;
            for (PcRow pc : manifest())
                if (pc.game.equals(game)) pcOrder.put(pc.key, i++);
            int last = -1;
            String lastKey = "";
            for (MenuRows.Row r : MenuRows.all()) {
                if (!r.inGame(ph, !ph) || !pcOrder.containsKey(r.key)) continue;
                final int at = pcOrder.get(r.key);
                assertTrue(game + ": " + r.key + " comes before " + lastKey + " on PC", at > last);
                last = at;
                lastKey = r.key;
            }
        }
    }

    @Test
    public void phoneOnlyRowsAreMarkedAndNotOnPc() throws IOException {
        final Set<String> pcKeys = new HashSet<>();
        for (PcRow pc : manifest()) pcKeys.add(pc.key);
        final Set<String> seen = new HashSet<>();
        for (MenuRows.Row r : MenuRows.all()) {
            assertTrue("key repeated: " + r.key, seen.add(r.key));
            assertFalse(r.key + ": a label", r.label.isEmpty());
            if (!r.kind.equals(MenuRows.INFO_ROW) && !r.key.equals("controls.pad_play"))  // (its help is the game's)
                assertFalse(r.key + ": help", r.help.isEmpty());
            if (!pcKeys.contains(r.key)) {
                assertTrue(r.key + " is not on PC: mark it phone-only (and say so in the change)", r.phoneOnly);
                assertEquals(r.key + ": a phone-only row says so", "PHONE".equals(r.badge) || r.key.equals("trophies.open"),
                        true);
            }
        }
    }

    @Test
    public void sectionsStartTheirTabs() {
        for (int t = 0; t < MenuRows.TABS.length; t++)
            for (String page : new String[] {MenuRows.MAIN, MenuRows.PAD, MenuRows.TOUCH})
                for (boolean ph : new boolean[] {true, false}) {
                    final List<MenuRows.Row> rows = MenuRows.rows(t, page, ph, !ph);
                    if (!rows.isEmpty()) assertFalse(MenuRows.TABS[t] + "/" + page + ": a section first",
                            rows.get(0).section.isEmpty());
                }
    }

    /** GameMenu builds its rows by key: each key it names is a row here (a typo would throw on the phone). */
    @Test
    public void gameMenuNamesOnlyRealRows() throws IOException {
        final String src = new String(Files.readAllBytes(
                repoFile("engine/android/src/main/java/com/ntrrecomp/engine/GameMenu.java").toPath()), StandardCharsets.UTF_8);
        final Matcher m = Pattern.compile("(?:row|toggle|choice|action|page|stepper|buttons|info|capture)Row\\(\\s*list,\\s*\"([a-z_.]+)\"").matcher(src);
        int found = 0;
        while (m.find()) {
            found++;
            final String key = m.group(1);
            if (key.endsWith(".")) {  // a family of rows ("bind.pad." + the DS button)
                boolean any = false;
                for (MenuRows.Row r : MenuRows.all()) any |= r.key.startsWith(key);
                assertTrue("no menu rows " + key + "*", any);
            } else {
                MenuRows.get(key);
            }
        }
        assertTrue("GameMenu builds its rows from MenuRows", found > 30);
    }
}
