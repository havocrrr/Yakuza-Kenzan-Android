package com.kenzanrecomp.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Modern Yakuza Kenzan! Android launcher with 4-tab sidebar navigation:
 *   1. Play (game status, active profile summary, prominent Launch button)
 *   2. Settings (full overlay.ini editor synced with the in-game F2 overlay)
 *   3. Controls (touch controls customization, sliders, layout reset, live gamepad detector)
 *   4. Tools & Logs (shader cache manager, save data info, Drive log sync, build info)
 */
public class SetupActivity extends Activity {
    private static final int REQUEST_CODE_DRIVE_LOG = 1001;
    private static final String BUILD_TAG = "v43q · S23 Turnip";

    // Theme palette (Obsidian / Crimson / Warm Gold)
    private static final int BG_ROOT      = Color.parseColor("#0D0E13");
    private static final int BG_SIDEBAR   = Color.parseColor("#12141C");
    private static final int BG_CARD      = Color.parseColor("#181B25");
    private static final int BG_CARD_ALT  = Color.parseColor("#1F2330");
    private static final int BORDER_SUB   = Color.parseColor("#2A2E3F");
    private static final int ACCENT_RED   = Color.parseColor("#C62828");
    private static final int ACCENT_RED_B = Color.parseColor("#E53935");
    private static final int ACCENT_GOLD  = Color.parseColor("#E6C07B");
    private static final int ACCENT_GREEN = Color.parseColor("#4CAF50");
    private static final int ACCENT_BLUE  = Color.parseColor("#1E88E5");
    private static final int ACCENT_TEAL  = Color.parseColor("#00897B");
    private static final int TEXT_MAIN    = Color.parseColor("#F1F3F8");
    private static final int TEXT_SUB     = Color.parseColor("#9BA3B8");
    private static final int TEXT_DIM     = Color.parseColor("#6E768B");

    private static final int TAB_PLAY     = 0;
    private static final int TAB_SETTINGS = 1;
    private static final int TAB_CONTROLS = 2;
    private static final int TAB_TOOLS    = 3;

    private int activeTab = TAB_PLAY;
    private String detectedRoot;
    private LinkedHashMap<String, String> iniValues = new LinkedHashMap<>();

    // Navigation & container views
    private final TextView[] navItems = new TextView[4];
    private LinearLayout contentContainer;
    private ScrollView contentScroll;
    private TextView sidebarQuickLaunch;

    // Live-updated dynamic views
    private TextView driveStatusView;
    private TextView driveLinkBtnView;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        super.onCreate(savedInstanceState);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= 21) {
            getWindow().setStatusBarColor(BG_SIDEBAR);
            getWindow().setNavigationBarColor(BG_ROOT);
        }

        buildShell();
        refreshAllState();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshAllState();
        DriveLogSync.syncIfNeededAsync(this, false, () -> runOnUiThread(this::updateDriveStatusViews));
    }

    private void buildShell() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.HORIZONTAL);
        root.setBackgroundColor(BG_ROOT);

        // --- Left Sidebar ---
        LinearLayout sidebar = new LinearLayout(this);
        sidebar.setOrientation(LinearLayout.VERTICAL);
        sidebar.setBackgroundColor(BG_SIDEBAR);
        sidebar.setPadding(dp(14), dp(18), dp(14), dp(16));
        LinearLayout.LayoutParams sideLp = new LinearLayout.LayoutParams(
                dp(208), LinearLayout.LayoutParams.MATCH_PARENT);
        root.addView(sidebar, sideLp);

        // Brand title
        TextView jpTitle = new TextView(this);
        jpTitle.setText("龍が如く 見参!");
        jpTitle.setTextColor(ACCENT_GOLD);
        jpTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        jpTitle.setTypeface(Typeface.DEFAULT_BOLD);
        sidebar.addView(jpTitle);

        TextView enTitle = new TextView(this);
        enTitle.setText("KENZAN!");
        enTitle.setTextColor(TEXT_MAIN);
        enTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 21);
        enTitle.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        enTitle.setPadding(0, dp(1), 0, dp(4));
        sidebar.addView(enTitle);

        TextView badge = new TextView(this);
        badge.setText(BUILD_TAG);
        badge.setTextColor(ACCENT_GOLD);
        badge.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f);
        badge.setTypeface(Typeface.DEFAULT_BOLD);
        badge.setPadding(dp(8), dp(3), dp(8), dp(3));
        badge.setBackground(makeRounded(Color.parseColor("#2A1D1B"), Color.parseColor("#6E2B2B"), dp(6), 1));
        LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        badgeLp.bottomMargin = dp(18);
        sidebar.addView(badge, badgeLp);

        // Navigation items
        String[] labels = {"▶   Play", "⚙   Settings", "🎮  Controls", "🛠  Tools & Logs"};
        for (int i = 0; i < labels.length; i++) {
            final int tabIdx = i;
            TextView item = new TextView(this);
            item.setText(labels[i]);
            item.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
            item.setTypeface(Typeface.DEFAULT_BOLD);
            item.setPadding(dp(12), dp(11), dp(12), dp(11));
            item.setOnClickListener(v -> selectTab(tabIdx));
            LinearLayout.LayoutParams itemLp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            itemLp.bottomMargin = dp(6);
            sidebar.addView(item, itemLp);
            navItems[i] = item;
        }

        // Flexible spacer
        View spacer = new View(this);
        sidebar.addView(spacer, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f));

        // Sidebar quick launch button
        sidebarQuickLaunch = new TextView(this);
        sidebarQuickLaunch.setText("▶  Launch Game");
        sidebarQuickLaunch.setGravity(Gravity.CENTER);
        sidebarQuickLaunch.setTextColor(Color.WHITE);
        sidebarQuickLaunch.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        sidebarQuickLaunch.setTypeface(Typeface.DEFAULT_BOLD);
        sidebarQuickLaunch.setPadding(dp(12), dp(11), dp(12), dp(11));
        sidebarQuickLaunch.setBackground(makeRounded(ACCENT_RED, ACCENT_RED_B, dp(10), 1));
        sidebarQuickLaunch.setOnClickListener(v -> startGame(
                detectedRoot != null ? detectedRoot : getPrimaryGameDir().getAbsolutePath()));
        sidebar.addView(sidebarQuickLaunch, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        // Subtle vertical divider
        View divider = new View(this);
        divider.setBackgroundColor(BORDER_SUB);
        root.addView(divider, new LinearLayout.LayoutParams(dp(1), LinearLayout.LayoutParams.MATCH_PARENT));

        // --- Right Content Area ---
        contentScroll = new ScrollView(this);
        contentScroll.setFillViewport(true);
        contentScroll.setBackgroundColor(BG_ROOT);

        contentContainer = new LinearLayout(this);
        contentContainer.setOrientation(LinearLayout.VERTICAL);
        contentContainer.setPadding(dp(22), dp(18), dp(22), dp(24));
        contentScroll.addView(contentContainer, new ScrollView.LayoutParams(
                ScrollView.LayoutParams.MATCH_PARENT, ScrollView.LayoutParams.WRAP_CONTENT));

        root.addView(contentScroll, new LinearLayout.LayoutParams(
                0, LinearLayout.LayoutParams.MATCH_PARENT, 1f));

        setContentView(root);
    }

    private void refreshAllState() {
        detectGameData();
        iniValues = OverlayConfig.loadIni(OverlayConfig.getOverlayIniFile(this));
        selectTab(activeTab);
    }

    private void detectGameData() {
        File primary = getPrimaryGameDir();
        if (!primary.exists()) {
            //noinspection ResultOfMethodCallIgnored
            primary.mkdirs();
        }
        boolean hasAllFiles = OverlayConfig.hasAllFilesAccess();
        detectedRoot = null;
        if (new File(primary, "PS3_GAME/USRDIR").isDirectory()) {
            detectedRoot = primary.getAbsolutePath();
        } else if (hasAllFiles && new File("/sdcard/Kenzan/PS3_GAME/USRDIR").isDirectory()) {
            detectedRoot = "/sdcard/Kenzan";
        }
    }

    private void selectTab(int tab) {
        activeTab = tab;
        for (int i = 0; i < navItems.length; i++) {
            boolean sel = (i == tab);
            navItems[i].setTextColor(sel ? Color.WHITE : TEXT_SUB);
            navItems[i].setBackground(sel
                    ? makeRounded(Color.parseColor("#2A171B"), ACCENT_RED_B, dp(10), 2)
                    : makeRounded(Color.TRANSPARENT, Color.TRANSPARENT, dp(10), 0));
        }
        sidebarQuickLaunch.setVisibility(tab == TAB_PLAY ? View.GONE : View.VISIBLE);

        contentContainer.removeAllViews();
        driveStatusView = null;
        driveLinkBtnView = null;

        switch (tab) {
            case TAB_PLAY:     renderPlayTab(); break;
            case TAB_SETTINGS: renderSettingsTab(); break;
            case TAB_CONTROLS: renderControlsTab(); break;
            case TAB_TOOLS:    renderToolsTab(); break;
        }
        contentScroll.scrollTo(0, 0);
    }

    // =========================================================================
    // TAB 1: PLAY
    // =========================================================================
    private void renderPlayTab() {
        boolean ready = detectedRoot != null;
        boolean hasAllFiles = OverlayConfig.hasAllFilesAccess();

        // Hero card
        LinearLayout hero = makeCard();
        LinearLayout headRow = new LinearLayout(this);
        headRow.setOrientation(LinearLayout.HORIZONTAL);
        headRow.setGravity(Gravity.CENTER_VERTICAL);
        hero.addView(headRow);

        LinearLayout titleCol = new LinearLayout(this);
        titleCol.setOrientation(LinearLayout.VERTICAL);
        TextView hTitle = new TextView(this);
        hTitle.setText("Ryu ga Gotoku Kenzan!");
        hTitle.setTextColor(TEXT_MAIN);
        hTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        hTitle.setTypeface(Typeface.DEFAULT_BOLD);
        titleCol.addView(hTitle);

        TextView hSub = new TextView(this);
        hSub.setText("Static Recompilation · arm64-v8a · Vulkan · Snapdragon 8 Gen 2");
        hSub.setTextColor(TEXT_SUB);
        hSub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        titleCol.addView(hSub);
        headRow.addView(titleCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        // Status pill
        TextView statusPill = new TextView(this);
        statusPill.setText(ready ? "● READY" : "● SETUP NEEDED");
        statusPill.setTextColor(ready ? Color.parseColor("#A5D6A7") : Color.parseColor("#FFE082"));
        statusPill.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        statusPill.setTypeface(Typeface.DEFAULT_BOLD);
        statusPill.setPadding(dp(10), dp(5), dp(10), dp(5));
        statusPill.setBackground(makeRounded(
                ready ? Color.parseColor("#18331D") : Color.parseColor("#332914"),
                ready ? ACCENT_GREEN : ACCENT_GOLD, dp(14), 1));
        headRow.addView(statusPill);

        // Active settings summary chips
        LinearLayout chipRow = new LinearLayout(this);
        chipRow.setOrientation(LinearLayout.HORIZONTAL);
        chipRow.setPadding(0, dp(12), 0, dp(10));
        String fps = OverlayConfig.getVal(iniValues, "KZ_FPS", "30");
        String turnip = OverlayConfig.getVal(iniValues, "KZ_TURNIP", "1");
        String scale = OverlayConfig.getVal(iniValues, "PS3RECOMP_RENDER_SCALE", "1");
        String prop = OverlayConfig.getVal(iniValues, "KZ_PROP_DIST", "100");
        String crowd = OverlayConfig.getVal(iniValues, "KZ_CROWD_CAP", "6");
        addChip(chipRow, fps + " FPS");
        addChip(chipRow, "1".equals(turnip) ? "Mesa 27 Turnip" : "Stock Vulkan");
        addChip(chipRow, scaleLabel(scale));
        addChip(chipRow, "0".equals(prop) ? "Props: Full" : "Props: " + prop + "m");
        addChip(chipRow, "0".equals(crowd) ? "Crowd: Full" : "Crowd: " + crowd);
        hero.addView(chipRow);

        // Path info
        TextView pathInfo = new TextView(this);
        pathInfo.setTextColor(TEXT_SUB);
        pathInfo.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        pathInfo.setLineSpacing(dp(2), 1.0f);
        if (ready) {
            pathInfo.setText("Game Data: " + detectedRoot + "/PS3_GAME\n"
                    + "Settings File: " + OverlayConfig.getOverlayIniFile(this).getAbsolutePath());
        } else {
            pathInfo.setText("Copy your dumped PS3_GAME folder into:\n"
                    + "  • /sdcard/Kenzan/PS3_GAME  (recommended — survives reinstalls)\n"
                    + "  • " + getPrimaryGameDir().getAbsolutePath() + "/PS3_GAME");
        }
        hero.addView(pathInfo);

        // Primary action row
        LinearLayout actionRow = new LinearLayout(this);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);
        actionRow.setPadding(0, dp(14), 0, 0);
        hero.addView(actionRow);

        TextView launchBtn = makeActionButton(
                ready ? "▶   Launch Yakuza Kenzan!" : "Game Data Not Found",
                ready ? ACCENT_RED : Color.parseColor("#353948"),
                ready ? ACCENT_RED_B : BORDER_SUB);
        launchBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        launchBtn.setEnabled(ready);
        launchBtn.setAlpha(ready ? 1f : 0.55f);
        launchBtn.setOnClickListener(v -> startGame(detectedRoot));
        LinearLayout.LayoutParams lLp = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.6f);
        lLp.rightMargin = dp(10);
        actionRow.addView(launchBtn, lLp);

        if (!ready) {
            TextView anywayBtn = makeActionButton("Launch Anyway", BG_CARD_ALT, BORDER_SUB);
            anywayBtn.setOnClickListener(v -> startGame(getPrimaryGameDir().getAbsolutePath()));
            actionRow.addView(anywayBtn, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        } else {
            TextView quickSettings = makeActionButton("⚙  Configure", BG_CARD_ALT, BORDER_SUB);
            quickSettings.setOnClickListener(v -> selectTab(TAB_SETTINGS));
            actionRow.addView(quickSettings, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.85f));
        }

        contentContainer.addView(hero);

        // Storage permission banner (only if not yet granted)
        if (!hasAllFiles) {
            LinearLayout permCard = makeCard();
            TextView pTitle = new TextView(this);
            pTitle.setText("Storage Access Recommended");
            pTitle.setTextColor(ACCENT_GOLD);
            pTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
            pTitle.setTypeface(Typeface.DEFAULT_BOLD);
            permCard.addView(pTitle);

            TextView pDesc = new TextView(this);
            pDesc.setText("Grant All-Files Access so your saves, shader cache, and overlay.ini settings persist in /sdcard/Kenzan across APK updates.");
            pDesc.setTextColor(TEXT_SUB);
            pDesc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
            pDesc.setPadding(0, dp(4), 0, dp(10));
            permCard.addView(pDesc);

            TextView pBtn = makeActionButton("Grant All-Files Access (/sdcard/Kenzan)", Color.parseColor("#2E7D32"), ACCENT_GREEN);
            pBtn.setOnClickListener(v -> requestStoragePermission());
            permCard.addView(pBtn);
            contentContainer.addView(permCard);
        }

        // Quick tips card
        LinearLayout tips = makeCard();
        addSectionHeader(tips, "In-Game Controls & Overlay");
        TextView tipBody = new TextView(this);
        tipBody.setText(
                "• Tap MENU at top-center in-game to open the touch-friendly settings overlay (all changes auto-save immediately).\n" +
                "• Tap EDIT in-game to drag and reposition any touch button or analog stick group.\n" +
                "• Bluetooth / USB controllers (DualSense, DS4, Xbox, Gamesir, Backbone) work automatically; tap HIDE to clear touch controls.");
        tipBody.setTextColor(TEXT_SUB);
        tipBody.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        tipBody.setLineSpacing(dp(3), 1.0f);
        tips.addView(tipBody);
        contentContainer.addView(tips);
    }

    // =========================================================================
    // TAB 2: SETTINGS (synced directly with overlay.ini)
    // =========================================================================
    private void renderSettingsTab() {
        addPageHeader("Game & Graphics Settings",
                "Synced with " + OverlayConfig.getOverlayIniFile(this).getAbsolutePath() + " — changes apply automatically.");

        // 1. Performance & Display
        LinearLayout perfCard = makeCard();
        addSectionHeader(perfCard, "Performance & Driver");
        addOptionRow(perfCard, "Frame Rate Cap", "KZ_FPS", "30",
                new String[]{"30 FPS", "60 FPS", "120 FPS"},
                new String[]{"30", "60", "120"});
        addOptionRow(perfCard, "Vulkan Driver", "KZ_TURNIP", "1",
                new String[]{"Turnip Mesa 27", "Stock Qualcomm"},
                new String[]{"1", "0"});
        addOptionRow(perfCard, "VSync / Present", "PS3RECOMP_VK_PRESENT", "fifo",
                new String[]{"FIFO (VSync)", "Mailbox", "Immediate"},
                new String[]{"fifo", "mailbox", "immediate"});
        contentContainer.addView(perfCard);

        // 2. Graphics & Quality
        LinearLayout gfxCard = makeCard();
        addSectionHeader(gfxCard, "Resolution & Image Quality");
        addOptionRow(gfxCard, "Internal Resolution", "PS3RECOMP_RENDER_SCALE", "1",
                new String[]{"720p (1x)", "1080p (1.5x)", "1440p (2x)"},
                new String[]{"1", "1.5", "2"});
        addOptionRow(gfxCard, "Anisotropic Filtering", "PS3RECOMP_ANISO", "4",
                new String[]{"Off", "2x", "4x", "8x", "16x"},
                new String[]{"1", "2", "4", "8", "16"});
        addOptionRow(gfxCard, "Anti-Aliasing", "PS3RECOMP_AA", "off",
                new String[]{"Off", "FXAA", "SMAA"},
                new String[]{"off", "fxaa", "smaa"});
        addOptionRow(gfxCard, "Upscaler", "PS3RECOMP_UPSCALE", "bilinear",
                new String[]{"Bilinear", "CAS", "FSR"},
                new String[]{"bilinear", "cas", "fsr"});
        contentContainer.addView(gfxCard);

        // 3. World & S23 Draw Distance Tuning
        LinearLayout worldCard = makeCard();
        addSectionHeader(worldCard, "World & S23 Draw Tuning");
        addOptionRow(worldCard, "Prop Draw Distance", "KZ_PROP_DIST", "100",
                new String[]{"60m", "80m", "100m", "130m", "160m", "Full"},
                new String[]{"60", "80", "100", "130", "160", "0"});
        addOptionRow(worldCard, "Small Prop Cull", "KZ_SIZE_CULL", "2",
                new String[]{"Off", "Gentle", "Balanced", "Aggr."},
                new String[]{"0", "1", "2", "3"});
        addOptionRow(worldCard, "Ambient Crowd Cap", "KZ_CROWD_CAP", "6",
                new String[]{"4", "6", "8", "10", "12", "Full"},
                new String[]{"4", "6", "8", "10", "12", "0"});
        addOptionRow(worldCard, "Shadow Range", "KZ_SHADOW_RANGE", "32",
                new String[]{"24m", "32m", "48m", "64m"},
                new String[]{"24", "32", "48", "64"});
        contentContainer.addView(worldCard);

        // 4. In-Game Overlay & HUD
        LinearLayout hudCard = makeCard();
        addSectionHeader(hudCard, "In-Game Overlay & HUD");
        addOptionRow(hudCard, "Performance HUD", "PS3_OVERLAY_HUD", "0",
                new String[]{"Off", "On"},
                new String[]{"0", "1"});
        addOptionRow(hudCard, "HUD Corner", "PS3_OVERLAY_HUD_CORNER", "1",
                new String[]{"Top-Left", "Top-Right", "Bot-Left", "Bot-Right"},
                new String[]{"0", "1", "2", "3"});
        addOptionRow(hudCard, "Frame-Time Graph", "PS3_OVERLAY_HUD_GRAPH", "0",
                new String[]{"Off", "On"},
                new String[]{"0", "1"});
        addOptionRow(hudCard, "CPU Usage Readout", "PS3_OVERLAY_HUD_CPU", "0",
                new String[]{"Off", "On"},
                new String[]{"0", "1"});
        addOptionRow(hudCard, "Overlay Theme", "PS3_OVERLAY_THEME", "hero",
                new String[]{"Hero", "Infamous"},
                new String[]{"hero", "infamous"});
        contentContainer.addView(hudCard);

        // Reset button
        LinearLayout resetRow = new LinearLayout(this);
        resetRow.setOrientation(LinearLayout.HORIZONTAL);
        TextView resetBtn = makeActionButton("↺  Reset to S23 Recommended Defaults", BG_CARD_ALT, ACCENT_GOLD);
        resetBtn.setTextColor(ACCENT_GOLD);
        resetBtn.setOnClickListener(v -> {
            LinkedHashMap<String, String> rec = OverlayConfig.getRecommendedDefaults();
            if (OverlayConfig.saveIni(OverlayConfig.getOverlayIniFile(this), rec)) {
                iniValues = OverlayConfig.loadIni(OverlayConfig.getOverlayIniFile(this));
                Toast.makeText(this, "S23 recommended settings saved!", Toast.LENGTH_SHORT).show();
                renderSettingsTabRefresh();
            } else {
                Toast.makeText(this, "Could not write overlay.ini", Toast.LENGTH_LONG).show();
            }
        });
        resetRow.addView(resetBtn, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        contentContainer.addView(resetRow);
    }

    private void renderSettingsTabRefresh() {
        int scrollY = contentScroll.getScrollY();
        selectTab(TAB_SETTINGS);
        contentScroll.post(() -> contentScroll.scrollTo(0, scrollY));
    }

    private void addOptionRow(LinearLayout card, String label, String key, String defVal,
                              String[] labels, String[] values) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(7), 0, dp(7));

        TextView lbl = new TextView(this);
        lbl.setText(label);
        lbl.setTextColor(TEXT_MAIN);
        lbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        row.addView(lbl, new LinearLayout.LayoutParams(dp(168), LinearLayout.LayoutParams.WRAP_CONTENT));

        LinearLayout pills = new LinearLayout(this);
        pills.setOrientation(LinearLayout.HORIZONTAL);
        pills.setGravity(Gravity.END | Gravity.CENTER_VERTICAL);
        String current = OverlayConfig.getVal(iniValues, key, defVal);

        for (int i = 0; i < labels.length; i++) {
            final String val = values[i];
            boolean active = current.equalsIgnoreCase(val);
            TextView pill = new TextView(this);
            pill.setText(labels[i]);
            pill.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            pill.setTypeface(active ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            pill.setTextColor(active ? Color.WHITE : TEXT_SUB);
            pill.setPadding(dp(10), dp(6), dp(10), dp(6));
            pill.setBackground(makeRounded(
                    active ? ACCENT_RED : BG_CARD_ALT,
                    active ? ACCENT_GOLD : BORDER_SUB, dp(8), 1));
            pill.setOnClickListener(v -> {
                Map<String, String> upd = new LinkedHashMap<>();
                upd.put(key, val);
                if (OverlayConfig.saveIni(OverlayConfig.getOverlayIniFile(this), upd)) {
                    iniValues.put(key, val);
                    renderSettingsTabRefresh();
                } else {
                    Toast.makeText(this, "Failed to save " + key, Toast.LENGTH_SHORT).show();
                }
            });
            LinearLayout.LayoutParams pLp = new LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
            pLp.leftMargin = dp(5);
            pills.addView(pill, pLp);
        }

        row.addView(pills, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        card.addView(row);
    }

    // =========================================================================
    // TAB 3: CONTROLS
    // =========================================================================
    private void renderControlsTab() {
        addPageHeader("Controls & Touch Overlay",
                "Customize on-screen DualShock 3 controls or connect a Bluetooth/USB gamepad.");

        // Connected Gamepad Card
        LinearLayout padCard = makeCard();
        addSectionHeader(padCard, "Physical Gamepad Status");
        List<String> pads = detectConnectedGamepads();
        TextView padTv = new TextView(this);
        if (pads.isEmpty()) {
            padTv.setText("No physical controller detected. Connect a DualSense, DS4, Xbox, Backbone, or Gamesir gamepad via Bluetooth or USB-C — SDL2 maps it automatically.");
            padTv.setTextColor(TEXT_SUB);
        } else {
            StringBuilder sb = new StringBuilder("Connected controller(s):\n");
            for (String p : pads) sb.append("  ● ").append(p).append('\n');
            padTv.setText(sb.toString().trim());
            padTv.setTextColor(Color.parseColor("#81C784"));
        }
        padTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        padCard.addView(padTv);
        contentContainer.addView(padCard);

        // Touch Controls Toggles Card
        LinearLayout touchCard = makeCard();
        addSectionHeader(touchCard, "On-Screen Touch Controls");

        addSwitchRow(touchCard, "Show Touch Controls",
                "Display virtual DualShock 3 buttons and sticks on launch",
                OverlayConfig.isTouchEnabled(this),
                checked -> OverlayConfig.touchPrefs(this).edit()
                        .putBoolean(OverlayConfig.KEY_TOUCH_ENABLED, checked).apply());

        addSwitchRow(touchCard, "Floating Analog Sticks",
                "Sticks center wherever your thumb lands inside the stick zone",
                OverlayConfig.isFloatingSticks(this),
                checked -> OverlayConfig.touchPrefs(this).edit()
                        .putBoolean(OverlayConfig.KEY_FLOATING_STICKS, checked).apply());

        addSwitchRow(touchCard, "Haptic Feedback",
                "Subtle tactile vibration when pressing touch buttons",
                OverlayConfig.isHapticsEnabled(this),
                checked -> OverlayConfig.touchPrefs(this).edit()
                        .putBoolean(OverlayConfig.KEY_HAPTICS, checked).apply());

        addSwitchRow(touchCard, "Show L3 / R3 Buttons",
                "Display dedicated L3 and R3 pill buttons near the bottom sticks",
                OverlayConfig.isShowL3R3(this),
                checked -> OverlayConfig.touchPrefs(this).edit()
                        .putBoolean(OverlayConfig.KEY_SHOW_L3R3, checked).apply());

        // Opacity slider (20..100%)
        addSliderRow(touchCard, "Button Opacity", 20, 100, OverlayConfig.getTouchOpacity(this), "%",
                val -> OverlayConfig.touchPrefs(this).edit()
                        .putInt(OverlayConfig.KEY_OPACITY, val).apply());

        // Scale slider (75..135%)
        addSliderRow(touchCard, "Button Scale", 75, 135, OverlayConfig.getTouchScale(this), "%",
                val -> OverlayConfig.touchPrefs(this).edit()
                        .putInt(OverlayConfig.KEY_SCALE, val).apply());

        contentContainer.addView(touchCard);

        // Layout Reset Card
        LinearLayout layoutCard = makeCard();
        addSectionHeader(layoutCard, "Custom Button Layout");
        TextView layoutDesc = new TextView(this);
        layoutDesc.setText("You can drag any button group or analog stick directly in-game by tapping EDIT at the top of the screen.");
        layoutDesc.setTextColor(TEXT_SUB);
        layoutDesc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        layoutDesc.setPadding(0, 0, 0, dp(10));
        layoutCard.addView(layoutDesc);

        TextView resetLayoutBtn = makeActionButton("↺  Reset Touch Layout to Default", BG_CARD_ALT, ACCENT_GOLD);
        resetLayoutBtn.setTextColor(ACCENT_GOLD);
        resetLayoutBtn.setOnClickListener(v -> {
            OverlayConfig.resetCustomLayout(this);
            Toast.makeText(this, "Touch layout reset to default", Toast.LENGTH_SHORT).show();
        });
        layoutCard.addView(resetLayoutBtn, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        contentContainer.addView(layoutCard);
    }

    private interface BoolCallback { void onChanged(boolean value); }
    private interface IntCallback { void onChanged(int value); }

    private void addSwitchRow(LinearLayout card, String title, String subtitle, boolean initial, BoolCallback cb) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(0, dp(7), 0, dp(7));

        LinearLayout textCol = new LinearLayout(this);
        textCol.setOrientation(LinearLayout.VERTICAL);
        TextView t = new TextView(this);
        t.setText(title);
        t.setTextColor(TEXT_MAIN);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        textCol.addView(t);

        TextView s = new TextView(this);
        s.setText(subtitle);
        s.setTextColor(TEXT_DIM);
        s.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        textCol.addView(s);
        row.addView(textCol, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        Switch sw = new Switch(this);
        sw.setChecked(initial);
        sw.setOnCheckedChangeListener((buttonView, isChecked) -> cb.onChanged(isChecked));
        row.addView(sw);
        card.addView(row);
    }

    private void addSliderRow(LinearLayout card, String title, int min, int max, int initial, String unit, IntCallback cb) {
        LinearLayout wrap = new LinearLayout(this);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setPadding(0, dp(8), 0, dp(6));

        LinearLayout head = new LinearLayout(this);
        head.setOrientation(LinearLayout.HORIZONTAL);
        TextView t = new TextView(this);
        t.setText(title);
        t.setTextColor(TEXT_MAIN);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        head.addView(t, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));

        TextView valTv = new TextView(this);
        valTv.setText(initial + unit);
        valTv.setTextColor(ACCENT_GOLD);
        valTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        valTv.setTypeface(Typeface.DEFAULT_BOLD);
        head.addView(valTv);
        wrap.addView(head);

        SeekBar sb = new SeekBar(this);
        sb.setMax(max - min);
        sb.setProgress(Math.max(0, Math.min(max - min, initial - min)));
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar seekBar, int progress, boolean fromUser) {
                int v = min + progress;
                valTv.setText(v + unit);
                if (fromUser) cb.onChanged(v);
            }
            @Override public void onStartTrackingTouch(SeekBar seekBar) {}
            @Override public void onStopTrackingTouch(SeekBar seekBar) {}
        });
        wrap.addView(sb);
        card.addView(wrap);
    }

    private List<String> detectConnectedGamepads() {
        List<String> out = new ArrayList<>();
        try {
            int[] ids = InputDevice.getDeviceIds();
            for (int id : ids) {
                InputDevice dev = InputDevice.getDevice(id);
                if (dev == null) continue;
                int src = dev.getSources();
                boolean isPad = (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                        || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
                if (isPad && !dev.isVirtual()) {
                    out.add(dev.getName());
                }
            }
        } catch (Throwable ignored) {}
        return out;
    }

    // =========================================================================
    // TAB 4: TOOLS & LOGS
    // =========================================================================
    private void renderToolsTab() {
        addPageHeader("Tools, Cache & Diagnostics",
                "Manage shader cache, inspect save data, and sync logs to Google Drive.");

        // Storage & Cache Card
        LinearLayout cacheCard = makeCard();
        addSectionHeader(cacheCard, "Storage & Shader Cache");

        File shaderDir = OverlayConfig.getShaderCacheDir(this);
        long cacheBytes = OverlayConfig.getDirSizeBytes(shaderDir);
        int cacheFiles = OverlayConfig.countFiles(shaderDir);

        File saveDir = OverlayConfig.getSaveDataDir(this);
        long saveBytes = OverlayConfig.getDirSizeBytes(saveDir);
        int saveFiles = OverlayConfig.countFiles(saveDir);

        File iniFile = OverlayConfig.getOverlayIniFile(this);

        TextView statsTv = new TextView(this);
        statsTv.setText(
                "Shader Cache:  " + OverlayConfig.formatBytes(cacheBytes) + " (" + cacheFiles + " files)\n" +
                "Save Data:       " + OverlayConfig.formatBytes(saveBytes) + " (" + saveFiles + " files)\n" +
                "Overlay Config: " + (iniFile.isFile() ? OverlayConfig.formatBytes(iniFile.length()) : "Not created yet")
                        + " — " + iniFile.getAbsolutePath());
        statsTv.setTextColor(TEXT_SUB);
        statsTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        statsTv.setLineSpacing(dp(3), 1.0f);
        statsTv.setPadding(0, 0, 0, dp(10));
        cacheCard.addView(statsTv);

        TextView clearCacheBtn = makeActionButton("🗑  Clear Shader Cache", Color.parseColor("#3E1F24"), ACCENT_RED_B);
        clearCacheBtn.setOnClickListener(v -> new AlertDialog.Builder(this)
                .setTitle("Clear Shader Cache?")
                .setMessage("This deletes compiled Vulkan pipelines and SPIR-V shaders ("
                        + OverlayConfig.formatBytes(cacheBytes) + "). Your saves and settings will NOT be touched. "
                        + "The next launch will rebuild shaders as you play.")
                .setPositiveButton("Clear Cache", (d, w) -> {
                    OverlayConfig.deleteChildren(shaderDir);
                    Toast.makeText(this, "Shader cache cleared", Toast.LENGTH_SHORT).show();
                    selectTab(TAB_TOOLS);
                })
                .setNegativeButton("Cancel", null)
                .show());
        cacheCard.addView(clearCacheBtn, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT));
        contentContainer.addView(cacheCard);

        // Logs & Google Drive Sync Card
        LinearLayout logCard = makeCard();
        addSectionHeader(logCard, "Logs & Google Drive Auto-Sync");

        driveStatusView = new TextView(this);
        driveStatusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        driveStatusView.setPadding(0, 0, 0, dp(10));
        logCard.addView(driveStatusView);

        LinearLayout btnRow = new LinearLayout(this);
        btnRow.setOrientation(LinearLayout.HORIZONTAL);

        driveLinkBtnView = makeActionButton("Link Drive Auto-Sync", ACCENT_BLUE, Color.parseColor("#64B5F6"));
        driveLinkBtnView.setOnClickListener(v -> linkDriveLogFile());
        LinearLayout.LayoutParams b1 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.3f);
        b1.rightMargin = dp(8);
        btnRow.addView(driveLinkBtnView, b1);

        TextView sendBtn = makeActionButton("Send Log to Drive", ACCENT_TEAL, Color.parseColor("#4DB6AC"));
        sendBtn.setOnClickListener(v -> sendLogToDrive());
        LinearLayout.LayoutParams b2 = new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.0f);
        b2.rightMargin = dp(8);
        btnRow.addView(sendBtn, b2);

        TextView viewBtn = makeActionButton("View Last Log", BG_CARD_ALT, BORDER_SUB);
        viewBtn.setOnClickListener(v -> showLastLog());
        btnRow.addView(viewBtn, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 0.9f));

        logCard.addView(btnRow);
        contentContainer.addView(logCard);
        updateDriveStatusViews();

        // Device & Build Info Card
        LinearLayout infoCard = makeCard();
        addSectionHeader(infoCard, "Device & Build Information");
        TextView infoTv = new TextView(this);
        infoTv.setText(
                "App Build:   " + BUILD_TAG + " (v43q · UI + Touch + SaveFix)\n" +
                "Device:       " + Build.MANUFACTURER + " " + Build.MODEL + "\n" +
                "Android:     Android " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")\n" +
                "ABI:           " + (Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "arm64-v8a"));
        infoTv.setTextColor(TEXT_SUB);
        infoTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        infoTv.setLineSpacing(dp(3), 1.0f);
        infoCard.addView(infoTv);
        contentContainer.addView(infoCard);
    }

    // =========================================================================
    // UI Helpers
    // =========================================================================
    private void addPageHeader(String title, String subtitle) {
        TextView t = new TextView(this);
        t.setText(title);
        t.setTextColor(TEXT_MAIN);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, 19);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        contentContainer.addView(t);

        TextView s = new TextView(this);
        s.setText(subtitle);
        s.setTextColor(TEXT_DIM);
        s.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        s.setPadding(0, dp(2), 0, dp(12));
        contentContainer.addView(s);
    }

    private LinearLayout makeCard() {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(16), dp(14), dp(16), dp(14));
        card.setBackground(makeRounded(BG_CARD, BORDER_SUB, dp(12), 1));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(12);
        card.setLayoutParams(lp);
        return card;
    }

    private void addSectionHeader(LinearLayout card, String text) {
        TextView h = new TextView(this);
        h.setText(text.toUpperCase());
        h.setTextColor(ACCENT_GOLD);
        h.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        h.setTypeface(Typeface.DEFAULT_BOLD);
        h.setPadding(0, 0, 0, dp(8));
        card.addView(h);
    }

    private void addChip(LinearLayout parent, String text) {
        TextView c = new TextView(this);
        c.setText(text);
        c.setTextColor(TEXT_MAIN);
        c.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        c.setPadding(dp(9), dp(4), dp(9), dp(4));
        c.setBackground(makeRounded(BG_CARD_ALT, BORDER_SUB, dp(8), 1));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.rightMargin = dp(6);
        parent.addView(c, lp);
    }

    private TextView makeActionButton(String text, int bg, int border) {
        TextView b = new TextView(this);
        b.setText(text);
        b.setGravity(Gravity.CENTER);
        b.setTextColor(Color.WHITE);
        b.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setPadding(dp(14), dp(11), dp(14), dp(11));
        b.setBackground(makeRounded(bg, border, dp(10), 1));
        return b;
    }

    private GradientDrawable makeRounded(int fillColor, int strokeColor, int radiusPx, int strokeDp) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fillColor);
        gd.setCornerRadius(radiusPx);
        if (strokeDp > 0) {
            gd.setStroke(dp(strokeDp), strokeColor);
        }
        return gd;
    }

    private String scaleLabel(String scale) {
        if ("1.5".equals(scale)) return "1080p (1.5x)";
        if ("2".equals(scale)) return "1440p (2x)";
        if ("3".equals(scale)) return "4K (3x)";
        return "720p (1x)";
    }

    // =========================================================================
    // Existing Actions (Storage, Launch, Drive Log Sync, Log Viewer)
    // =========================================================================
    private File getPrimaryGameDir() {
        return new File(OverlayConfig.getBaseExtDir(this), "game");
    }

    private File getLogDir() {
        return DriveLogSync.getLogDir(this);
    }

    private void updateDriveStatusViews() {
        if (driveStatusView == null || driveLinkBtnView == null) return;
        boolean linked = DriveLogSync.hasLinkedUri(this);
        driveStatusView.setText(DriveLogSync.getStatusText(this));
        driveStatusView.setTextColor(linked ? Color.parseColor("#81C784") : TEXT_SUB);
        driveLinkBtnView.setText(linked ? "Drive Auto-Sync: ON (Change)" : "Link Drive Auto-Sync");
        driveLinkBtnView.setBackground(makeRounded(
                linked ? Color.parseColor("#2E7D32") : ACCENT_BLUE,
                linked ? ACCENT_GREEN : Color.parseColor("#64B5F6"), dp(10), 1));
    }

    private void linkDriveLogFile() {
        try {
            Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("text/plain");
            i.putExtra(Intent.EXTRA_TITLE, DriveLogSync.COMBINED_NAME);
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_WRITE_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            startActivityForResult(i, REQUEST_CODE_DRIVE_LOG);
        } catch (Exception e) {
            Toast.makeText(this, "Could not open file picker: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_CODE_DRIVE_LOG && resultCode == RESULT_OK && data != null && data.getData() != null) {
            Uri uri = data.getData();
            DriveLogSync.saveLinkedUri(this, uri);
            updateDriveStatusViews();
            Toast.makeText(this, "Drive log auto-sync linked! Uploading latest log...", Toast.LENGTH_SHORT).show();
            DriveLogSync.syncIfNeededAsync(this, true, () -> runOnUiThread(() -> {
                updateDriveStatusViews();
                Toast.makeText(this, DriveLogSync.getStatusText(this), Toast.LENGTH_SHORT).show();
            }));
        }
    }

    private void sendLogToDrive() {
        File combined = DriveLogSync.buildCombinedLogFile(this);
        if (combined == null || !combined.isFile()) {
            Toast.makeText(this, "No logs found yet. Launch the game first.", Toast.LENGTH_SHORT).show();
            return;
        }
        Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("text/plain");
        send.putExtra(Intent.EXTRA_SUBJECT, DriveLogSync.COMBINED_NAME);
        send.putExtra(Intent.EXTRA_STREAM, LogFileProvider.LOG_URI);
        send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            send.setPackage("com.google.android.apps.docs");
            if (send.resolveActivity(getPackageManager()) != null) {
                startActivity(send);
                return;
            }
        } catch (Exception ignored) {}
        send.setPackage(null);
        try {
            startActivity(Intent.createChooser(send, "Send Kenzan Log to Drive"));
        } catch (Exception e) {
            Toast.makeText(this, "Share failed: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private void requestStoragePermission() {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName()));
                startActivity(i);
            } catch (Exception e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        }
    }

    private void startGame(String vfsRoot) {
        Intent i = new Intent(this, KenzanActivity.class);
        if (vfsRoot != null) i.putExtra("vfs_root", vfsRoot);
        startActivity(i);
    }

    private void showLastLog() {
        File errFile = new File(getLogDir(), "last_run_err.txt");
        File outFile = new File(getLogDir(), "last_run_out.txt");
        String logText = DriveLogSync.readDisplayLog(errFile, outFile, 16000, 12000);
        if (logText.isEmpty()) logText = "No logs found yet at " + getLogDir().getAbsolutePath();
        final String copyText = logText;

        TextView tv = new TextView(this);
        tv.setText(logText);
        tv.setTextColor(Color.WHITE);
        tv.setBackgroundColor(BG_ROOT);
        tv.setTypeface(Typeface.MONOSPACE);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 10);
        tv.setPadding(dp(12), dp(12), dp(12), dp(12));
        ScrollView sv = new ScrollView(this);
        sv.addView(tv);

        new AlertDialog.Builder(this)
                .setTitle("Last Run Logs")
                .setView(sv)
                .setPositiveButton("Close", null)
                .setNeutralButton("Copy Log", (d, w) -> {
                    ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
                    if (cm != null) {
                        cm.setPrimaryClip(ClipData.newPlainText("Kenzan Log", copyText));
                        Toast.makeText(this, "Log copied to clipboard", Toast.LENGTH_SHORT).show();
                    }
                })
                .setNegativeButton("Send to Drive", (d, w) -> sendLogToDrive())
                .show();
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }
}
