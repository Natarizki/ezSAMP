package com.sampmobile.launcher.ui.fragment;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.EditorInfo;
import android.widget.ArrayAdapter;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.Filter;
import android.widget.ImageView;
import android.widget.RelativeLayout;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.NonNull;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.content.FileProvider;
import androidx.fragment.app.Fragment;

import com.google.android.material.textfield.MaterialAutoCompleteTextView;
import com.joom.paranoid.Obfuscate;
import com.sampmobile.launcher.BuildConfig;
import com.sampmobile.launcher.R;
import com.sampmobile.launcher.ui.GameDataImportDialog;
import com.sampmobile.launcher.ui.widget.GtaOptionView;
import com.sampmobile.launcher.ui.widget.GtaSaSliderView;
import com.sampmobile.launcher.ui.widget.GtaTabStrip;
import com.sampmobile.launcher.update.AppUpdateManager;
import com.sampmobile.launcher.utils.ClientSettings;
import com.sampmobile.launcher.utils.I18n;
import com.sampmobile.launcher.utils.LauncherBackdropManager;
import com.sampmobile.launcher.utils.LauncherThemeManager;
import com.sampmobile.launcher.utils.LocaleManager;
import com.sampmobile.launcher.utils.ServerJoinProfileStore;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

@Obfuscate
public class SettingsPageFragment extends Fragment implements LauncherThemeManager.ThemeListener {

    private static final int CAT_MULTIPLAYER = 0;
    private static final int CAT_APPEARANCE  = 1;
    private static final int CAT_GRAPHICS    = 2;
    private static final int CAT_CONTROLS    = 3;
    private static final int CAT_HUD_CHAT    = 4;
    private static final int CAT_AUDIO       = 5;
    private static final int CAT_GAMEDATA    = 6;
    private static final int CAT_SCREENSHOTS = 7;
    private static final int CAT_HELP_ABOUT  = 8;

    private static final int[] CATEGORY_TITLE_RES = {
            R.string.settings_cat_multiplayer,
            R.string.settings_cat_appearance,
            R.string.settings_cat_graphics,
            R.string.settings_cat_controls,
            R.string.settings_cat_hud_chat,
            R.string.settings_cat_audio,
            R.string.settings_cat_gamedata,
            R.string.settings_cat_screenshots,
            R.string.settings_cat_help_about
    };

    private static final int[] PANEL_LAYOUTS = {
            R.layout.settings_panel_multiplayer,
            R.layout.settings_panel_appearance,
            R.layout.settings_panel_graphics,
            R.layout.settings_panel_controls,
            R.layout.settings_panel_hud_chat,
            R.layout.settings_panel_audio,
            R.layout.settings_panel_gamedata,
            R.layout.settings_panel_screenshots,
            R.layout.settings_panel_help_about
    };

    private static final int[][] THEME_PRESETS = {
            {R.id.btn_theme_gold,      0xFFF2B32C},
            {R.id.btn_theme_champagne, 0xFFE6C786},
            {R.id.btn_theme_silver,    0xFFDCE4F0},
            {R.id.btn_theme_cyan,      0xFF2DD4BF},
            {R.id.btn_theme_iceblue,   0xFF67C8FF},
            {R.id.btn_theme_green,     0xFF34D399},
            {R.id.btn_theme_amber,     0xFFFB923C},
            {R.id.btn_theme_red,       0xFFF43F5E},
            {R.id.btn_theme_sakura,    0xFFF48FB1},
            {R.id.btn_theme_lavender,  0xFFA78BFA},
            {R.id.btn_theme_blue,      0xFF60A5FA},
            {R.id.btn_theme_slate,     0xFF94A3B8}
    };

    private static int sLastCategory = CAT_MULTIPLAYER;
    private int currentCategory = CAT_MULTIPLAYER;
    private boolean showingDlCacheSubTab = false;
    final ExecutorService ioExecutor = Executors.newSingleThreadExecutor();
    private final SettingsScreenshotController screenshotController = new SettingsScreenshotController(this);
    private final SettingsDiagnosticsController diagnosticsController = new SettingsDiagnosticsController(this);
    private final SettingsGameDataController gameDataController = new SettingsGameDataController(this);
    private final SettingsArtworkCacheController artworkCacheController = new SettingsArtworkCacheController(this);
    private View rootView;
    private GtaTabStrip settingsTabs;

    private View[] categoryPanels;

    private EditText et_settings_nickname;
    private GtaOptionView samp_version, charset, fps_limit;
    private MaterialAutoCompleteTextView game_version;
    private GtaOptionView dropdown_aspect_ratio, dropdown_visual_fx, dropdown_shadows, dropdown_car_reflections, dropdown_traffic_mode;
    private GtaOptionView dropdown_ped_cam_zoom, dropdown_veh_cam_height;
    private GtaOptionView dropdown_radio_station, dropdown_voice_mic_mode;
    private GtaOptionView dropdown_crosshair_style, dropdown_font_family;
    private GtaOptionView dropdown_app_language;

    private TextView btn_gfx_preset_low, btn_gfx_preset_med, btn_gfx_preset_high, btn_gfx_preset_ultra;

    // 数据缓存二级子栏切换
    private TextView btn_data_sub_base, btn_data_sub_dlcache;
    private View layout_data_sub_base, layout_data_sub_dlcache;

    final ActivityResultLauncher<String[]> gameDataZipPicker =
            registerForActivityResult(new ActivityResultContracts.OpenDocument(), uri -> {
                if (uri != null && isAdded()) {
                    GameDataImportDialog.startImport(requireActivity(), uri, gameDataController::refreshVerification);
                }
            });

    final ActivityResultLauncher<String[]> artworkCachePicker =
            registerForActivityResult(new ActivityResultContracts.OpenMultipleDocuments(), uris -> {
                if (uris != null && !uris.isEmpty() && isAdded()) {
                    artworkCacheController.onDocumentsPicked(uris);
                }
            });

    final ActivityResultLauncher<Uri> artworkCacheFolderPicker =
            registerForActivityResult(new ActivityResultContracts.OpenDocumentTree(), treeUri -> {
                if (treeUri != null && isAdded()) {
                    artworkCacheController.onFolderPicked(treeUri);
                }
            });

    final ActivityResultLauncher<String[]> backdropImagePicker =
            registerForActivityResult(new ActivityResultContracts.OpenDocument(), uri -> {
                if (uri != null && isAdded()) {
                    importCustomBackdrop(uri);
                }
            });

    private Switch voice, timestamp, fullscreen, displayfps, systemkeyboard;
    private Switch headmove_switch, switch_invert_look, switch_auto_climb;
    private Switch switch_frame_limiter, switch_free_cam, switch_first_person_look;
    private Switch switch_vibration, switch_radio_autotune;
    private Switch switch_km_enabled, switch_joypad_invert_x, switch_joypad_invert_y;
    private Switch switch_voice_mic_enable, switch_voice_speaker_list, switch_voice_balancer, switch_voice_filter;
    private Switch switch_show_gta_hud, switch_show_radar, switch_radar_tap_map, switch_show_nametag_weapon;
    private Switch switch_show_death_window, switch_show_nametags;
    private Switch switch_gta_subtitles, switch_chat_shadow;

    private View restore_button;
    private View chat_minus, chat_plus;
    private TextView chat_strings;

    // 全色域主题配色控件
    private View v_theme_swatch;
    private EditText et_theme_hex;
    private GtaSaSliderView slider_theme_hue, slider_theme_sat, slider_theme_val;
    private TextView tv_theme_hue_val, tv_theme_sat_val, tv_theme_val_val;
    private final TextView[] themePresetButtons = new TextView[THEME_PRESETS.length];
    private float themeH = 38f;
    private float themeS = 0.82f;
    private float themeV = 0.95f;
    private boolean syncingThemeControls = false;
    private int pendingAccentColor = 0;
    private boolean hasPendingAccentColor = false;
    private boolean themeFrameScheduled = false;

    private View fl_backdrop_preview;
    private ImageView iv_backdrop_preview;
    private View v_backdrop_preview_scrim;
    private TextView tv_backdrop_status;
    private TextView btn_backdrop_pick;
    private TextView btn_backdrop_reset;
    private GtaSaSliderView slider_backdrop_dim;
    private TextView tv_backdrop_dim_val;

    private GtaSaSliderView font_size_slider, chatposx_slider, chatposy_slider, chatsizex_slider, chatsizey_slider;
    private TextView font_size_value, chatposx_value, chatposy_value, chatsizex_value, chatsizey_value;

    private GtaSaSliderView slider_resolution, slider_draw_distance, slider_brightness;
    private TextView tv_resolution_val, tv_draw_distance_val, tv_brightness_val;

    private GtaSaSliderView slider_cam_sens_x, slider_cam_sens_y, slider_cam_sens_foot, slider_cam_sens_veh, slider_cam_sens_aim;
    private TextView tv_cam_sens_x_val, tv_cam_sens_y_val, tv_cam_sens_foot_val, tv_cam_sens_veh_val, tv_cam_sens_aim_val;

    private GtaSaSliderView slider_sfx_volume, slider_music_volume, slider_voice_volume, slider_voice_mic_volume, slider_voice_btn_size;
    private TextView tv_sfx_volume_val, tv_music_volume_val, tv_voice_volume_val, tv_voice_mic_volume_val, tv_voice_btn_size_val;

    private GtaSaSliderView slider_nametag_size, slider_textlabel_size;
    private TextView tv_nametag_size_val, tv_textlabel_size_val;

    // 截图模式按钮
    private TextView btn_ss_mode_hud, btn_ss_mode_game;

    // 客户端版本更新与帮助关于
    private TextView tv_general_version_line, btn_check_update_quick;
    private TextView tv_help_mods_body, tv_help_faq_body, tv_help_commands;
    private TextView tv_about_version_line, tv_about_summary, btn_check_update;

    ClientSettings settings;
    private boolean updatingWidgets = false;
    private long boundSettingsGen = -1L;
    private boolean pageEverShown = false;
    private final boolean[] categoryLoaded = new boolean[PANEL_LAYOUTS.length];
    private RelativeLayout game_version_layout;

    /**
     * Inflates the settings page piecewise: the frame first, then one panel per {@link #step()}.
     * The launcher runs a step per idle slot, so pre-warming views never blocks a frame for long.
     */
    public static final class ViewBuilder {
        private final LayoutInflater inflater;
        private final View root;
        private final ViewGroup panels;
        private int next;

        public ViewBuilder(LayoutInflater inflater, ViewGroup parent) {
            this.inflater = inflater;
            this.root = inflater.inflate(R.layout.fragment_settings_page, parent, false);
            this.panels = root.findViewById(R.id.settings_panels);
        }

        /** Inflates the next panel; returns true while panels remain. */
        public boolean step() {
            if (next < PANEL_LAYOUTS.length) {
                inflater.inflate(PANEL_LAYOUTS[next++], panels, true);
            }
            return next < PANEL_LAYOUTS.length;
        }

        public View finish() {
            while (step()) {
            }
            return root;
        }
    }

    private View prebuiltView;

    public SettingsPageFragment() {
    }

    /** Hands over a page view built ahead of time by {@link ViewBuilder}. */
    public void setPrebuiltView(View view) {
        this.prebuiltView = view;
    }

    @Override
    public View onCreateView(LayoutInflater inflater, ViewGroup container, Bundle savedInstanceState) {
        View view = prebuiltView != null ? prebuiltView : new ViewBuilder(inflater, container).finish();
        prebuiltView = null;
        this.rootView = view;
        settings = ClientSettings.loadLauncher(requireContext());

        initViews(view);
        setupCategoryNavigation(view);
        setupListeners(view);
        setWidgetsForSettings();
        boundSettingsGen = ClientSettings.currentGeneration();

        LauncherThemeManager.addListener(this);
        onThemeColorChanged(LauncherThemeManager.getAccentColor(requireContext()));

        View parent = (View) view.getParent();
        if (parent != null && parent.getVisibility() == View.VISIBLE) {
            onPageShown();
        }
        return view;
    }

    public void onPageShown() {
        if (!isAdded() || rootView == null) return;
        pageEverShown = true;
        long curGen = ClientSettings.currentGeneration();
        if (curGen != boundSettingsGen) {
            settings = ClientSettings.loadLauncher(requireContext());
            setWidgetsForSettings();
            boundSettingsGen = curGen;
        }
        ensureCategoryLoaded(currentCategory);
    }

    /** Called by MainActivity only when actually returning from the :game process. */
    public void onReturningFromGame() {
        categoryLoaded[CAT_GAMEDATA] = false;
        categoryLoaded[CAT_SCREENSHOTS] = false;
        categoryLoaded[CAT_HELP_ABOUT] = false;
        boundSettingsGen = -1L;
        if (isAdded() && rootView != null) {
            View parent = (View) rootView.getParent();
            if (parent != null && parent.getVisibility() == View.VISIBLE) {
                onPageShown();
            }
        }
    }

    /** 供 MainActivity 在缺少游戏数据时一键切到「数据缓存 → 基础游戏数据包」选项卡。 */
    public void openGameDataTab() {
        if (categoryPanels == null) return;
        selectDataSubTab(false);
        if (settingsTabs != null) {
            settingsTabs.setSelectedTab(CAT_GAMEDATA, false);
        }
        switchCategory(CAT_GAMEDATA);
    }

    @Override
    public void onDestroyView() {
        gameDataController.cancelActiveDownload();
        LauncherThemeManager.removeListener(this);
        super.onDestroyView();
    }

    @Override
    public void onDestroy() {
        gameDataController.cancelActiveDownload();
        super.onDestroy();
        ioExecutor.shutdownNow();
    }

    @Override
    public void onThemeColorChanged(int accentColor) {
        if (rootView == null || !isAdded()) return;
        LauncherThemeManager.applyThemeToTree(rootView, accentColor);
        updateThemePickerVisuals(accentColor);
        updateGraphicsPresetUI();
        updateScreenshotModeUI();
        updateDataSubTabUI();
        gameDataController.updateFilterUI();
        gameDataController.updateDownloadButtonUI();
        artworkCacheController.updateTheme(accentColor);
        screenshotController.notifyThemeChanged();
    }

    private void initViews(View view) {
        et_settings_nickname = view.findViewById(R.id.et_settings_nickname);
        samp_version = view.findViewById(R.id.samp_version);
        game_version = view.findViewById(R.id.game_version);
        charset = view.findViewById(R.id.charset);
        game_version_layout = view.findViewById(R.id.game_version_layout);

        tv_general_version_line = view.findViewById(R.id.tv_general_version_line);
        btn_check_update_quick = view.findViewById(R.id.btn_check_update_quick);

        v_theme_swatch = view.findViewById(R.id.v_theme_swatch);
        et_theme_hex = view.findViewById(R.id.et_theme_hex);
        slider_theme_hue = view.findViewById(R.id.slider_theme_hue);
        slider_theme_sat = view.findViewById(R.id.slider_theme_sat);
        slider_theme_val = view.findViewById(R.id.slider_theme_val);
        tv_theme_hue_val = view.findViewById(R.id.tv_theme_hue_val);
        tv_theme_sat_val = view.findViewById(R.id.tv_theme_sat_val);
        tv_theme_val_val = view.findViewById(R.id.tv_theme_val_val);
        if (slider_theme_hue != null) {
            slider_theme_hue.setRainbowMode(true);
        }
        for (int i = 0; i < THEME_PRESETS.length; i++) {
            themePresetButtons[i] = view.findViewById(THEME_PRESETS[i][0]);
        }

        fl_backdrop_preview = view.findViewById(R.id.fl_backdrop_preview);
        iv_backdrop_preview = view.findViewById(R.id.iv_backdrop_preview);
        v_backdrop_preview_scrim = view.findViewById(R.id.v_backdrop_preview_scrim);
        tv_backdrop_status = view.findViewById(R.id.tv_backdrop_status);
        btn_backdrop_pick = view.findViewById(R.id.btn_backdrop_pick);
        btn_backdrop_reset = view.findViewById(R.id.btn_backdrop_reset);
        slider_backdrop_dim = view.findViewById(R.id.slider_backdrop_dim);
        tv_backdrop_dim_val = view.findViewById(R.id.tv_backdrop_dim_val);

        btn_gfx_preset_low = view.findViewById(R.id.btn_gfx_preset_low);
        btn_gfx_preset_med = view.findViewById(R.id.btn_gfx_preset_med);
        btn_gfx_preset_high = view.findViewById(R.id.btn_gfx_preset_high);
        btn_gfx_preset_ultra = view.findViewById(R.id.btn_gfx_preset_ultra);

        btn_data_sub_base = view.findViewById(R.id.btn_data_sub_base);
        btn_data_sub_dlcache = view.findViewById(R.id.btn_data_sub_dlcache);
        layout_data_sub_base = view.findViewById(R.id.layout_data_sub_base);
        layout_data_sub_dlcache = view.findViewById(R.id.layout_data_sub_dlcache);

        dropdown_aspect_ratio = view.findViewById(R.id.dropdown_aspect_ratio);
        dropdown_visual_fx = view.findViewById(R.id.dropdown_visual_fx);
        dropdown_shadows = view.findViewById(R.id.dropdown_shadows);
        dropdown_car_reflections = view.findViewById(R.id.dropdown_car_reflections);
        dropdown_traffic_mode = view.findViewById(R.id.dropdown_traffic_mode);
        dropdown_ped_cam_zoom = view.findViewById(R.id.dropdown_ped_cam_zoom);
        dropdown_veh_cam_height = view.findViewById(R.id.dropdown_veh_cam_height);
        dropdown_radio_station = view.findViewById(R.id.dropdown_radio_station);
        dropdown_voice_mic_mode = view.findViewById(R.id.dropdown_voice_mic_mode);
        dropdown_crosshair_style = view.findViewById(R.id.dropdown_crosshair_style);
        dropdown_font_family = view.findViewById(R.id.dropdown_font_family);
        dropdown_app_language = view.findViewById(R.id.dropdown_app_language);

        voice = view.findViewById(R.id.voice_switch);
        timestamp = view.findViewById(R.id.timestamp_switch);
        fullscreen = view.findViewById(R.id.fullscreen_switch);
        displayfps = view.findViewById(R.id.displayfps_switch);
        systemkeyboard = view.findViewById(R.id.systemkeyboard_switch);

        headmove_switch = view.findViewById(R.id.headmove_switch);
        switch_invert_look = view.findViewById(R.id.switch_invert_look);
        switch_auto_climb = view.findViewById(R.id.switch_auto_climb);
        switch_frame_limiter = view.findViewById(R.id.switch_frame_limiter);
        switch_free_cam = view.findViewById(R.id.switch_free_cam);
        switch_first_person_look = view.findViewById(R.id.switch_first_person_look);
        switch_vibration = view.findViewById(R.id.switch_vibration);
        switch_radio_autotune = view.findViewById(R.id.switch_radio_autotune);

        switch_km_enabled = view.findViewById(R.id.switch_km_enabled);
        switch_joypad_invert_x = view.findViewById(R.id.switch_joypad_invert_x);
        switch_joypad_invert_y = view.findViewById(R.id.switch_joypad_invert_y);

        switch_voice_mic_enable = view.findViewById(R.id.switch_voice_mic_enable);
        switch_voice_speaker_list = view.findViewById(R.id.switch_voice_speaker_list);
        switch_voice_balancer = view.findViewById(R.id.switch_voice_balancer);
        switch_voice_filter = view.findViewById(R.id.switch_voice_filter);

        switch_show_gta_hud = view.findViewById(R.id.switch_show_gta_hud);
        switch_show_radar = view.findViewById(R.id.switch_show_radar);
        switch_radar_tap_map = view.findViewById(R.id.switch_radar_tap_map);
        switch_show_nametag_weapon = view.findViewById(R.id.switch_show_nametag_weapon);
        switch_show_death_window = view.findViewById(R.id.switch_show_death_window);
        switch_show_nametags = view.findViewById(R.id.switch_show_nametags);
        switch_gta_subtitles = view.findViewById(R.id.switch_gta_subtitles);
        switch_chat_shadow = view.findViewById(R.id.switch_chat_shadow);

        restore_button = view.findViewById(R.id.restore_button);
        chat_minus = view.findViewById(R.id.chat_minus);
        chat_strings = view.findViewById(R.id.chat_strings);
        chat_plus = view.findViewById(R.id.chat_plus);
        fps_limit = view.findViewById(R.id.fps_limit);

        font_size_slider = view.findViewById(R.id.fontsize_slider);
        font_size_value = view.findViewById(R.id.fontsize_value);
        chatposx_slider = view.findViewById(R.id.chatposx_slider);
        chatposx_value = view.findViewById(R.id.chatposx_value);
        chatposy_slider = view.findViewById(R.id.chatposy_slider);
        chatposy_value = view.findViewById(R.id.chatposy_value);
        chatsizex_slider = view.findViewById(R.id.chatsizex_slider);
        chatsizex_value = view.findViewById(R.id.chatsizex_value);
        chatsizey_slider = view.findViewById(R.id.chatsizey_slider);
        chatsizey_value = view.findViewById(R.id.chatsizey_value);

        slider_resolution = view.findViewById(R.id.slider_resolution);
        tv_resolution_val = view.findViewById(R.id.tv_resolution_val);
        slider_draw_distance = view.findViewById(R.id.slider_draw_distance);
        tv_draw_distance_val = view.findViewById(R.id.tv_draw_distance_val);
        slider_brightness = view.findViewById(R.id.slider_brightness);
        tv_brightness_val = view.findViewById(R.id.tv_brightness_val);

        slider_cam_sens_x = view.findViewById(R.id.slider_cam_sens_x);
        tv_cam_sens_x_val = view.findViewById(R.id.tv_cam_sens_x_val);
        slider_cam_sens_y = view.findViewById(R.id.slider_cam_sens_y);
        tv_cam_sens_y_val = view.findViewById(R.id.tv_cam_sens_y_val);
        slider_cam_sens_foot = view.findViewById(R.id.slider_cam_sens_foot);
        tv_cam_sens_foot_val = view.findViewById(R.id.tv_cam_sens_foot_val);
        slider_cam_sens_veh = view.findViewById(R.id.slider_cam_sens_veh);
        tv_cam_sens_veh_val = view.findViewById(R.id.tv_cam_sens_veh_val);
        slider_cam_sens_aim = view.findViewById(R.id.slider_cam_sens_aim);
        tv_cam_sens_aim_val = view.findViewById(R.id.tv_cam_sens_aim_val);

        slider_sfx_volume = view.findViewById(R.id.slider_sfx_volume);
        tv_sfx_volume_val = view.findViewById(R.id.tv_sfx_volume_val);
        slider_music_volume = view.findViewById(R.id.slider_music_volume);
        tv_music_volume_val = view.findViewById(R.id.tv_music_volume_val);
        slider_voice_volume = view.findViewById(R.id.slider_voice_volume);
        tv_voice_volume_val = view.findViewById(R.id.tv_voice_volume_val);
        slider_voice_mic_volume = view.findViewById(R.id.slider_voice_mic_volume);
        tv_voice_mic_volume_val = view.findViewById(R.id.tv_voice_mic_volume_val);
        slider_voice_btn_size = view.findViewById(R.id.slider_voice_btn_size);
        tv_voice_btn_size_val = view.findViewById(R.id.tv_voice_btn_size_val);

        slider_nametag_size = view.findViewById(R.id.slider_nametag_size);
        tv_nametag_size_val = view.findViewById(R.id.tv_nametag_size_val);
        slider_textlabel_size = view.findViewById(R.id.slider_textlabel_size);
        tv_textlabel_size_val = view.findViewById(R.id.tv_textlabel_size_val);

        // 截图相册
        btn_ss_mode_hud = view.findViewById(R.id.btn_ss_mode_hud);
        btn_ss_mode_game = view.findViewById(R.id.btn_ss_mode_game);
        screenshotController.bindViews(view);

        // 诊断与日志反馈
        diagnosticsController.bindViews(view);

        // 帮助与关于
        tv_help_mods_body = view.findViewById(R.id.tv_help_mods_body);
        tv_help_faq_body = view.findViewById(R.id.tv_help_faq_body);
        tv_help_commands = view.findViewById(R.id.tv_help_commands);
        tv_about_version_line = view.findViewById(R.id.tv_about_version_line);
        tv_about_summary = view.findViewById(R.id.tv_about_summary);
        btn_check_update = view.findViewById(R.id.btn_check_update);

        // 数据缓存（基础数据包校验 + 0.3.DL 自定义模型缓存）
        gameDataController.bindViews(view);
        artworkCacheController.bindViews(view);
    }

    private void setupCategoryNavigation(View view) {
        categoryPanels = new View[]{
                view.findViewById(R.id.panel_multiplayer),
                view.findViewById(R.id.panel_appearance),
                view.findViewById(R.id.panel_graphics),
                view.findViewById(R.id.panel_controls),
                view.findViewById(R.id.panel_hud_chat),
                view.findViewById(R.id.panel_audio),
                view.findViewById(R.id.panel_gamedata),
                view.findViewById(R.id.panel_screenshots),
                view.findViewById(R.id.panel_help_about)
        };

        if (sLastCategory < 0 || sLastCategory >= categoryPanels.length) {
            sLastCategory = CAT_MULTIPLAYER;
        }

        settingsTabs = view.findViewById(R.id.settings_tabs);
        String[] titles = new String[CATEGORY_TITLE_RES.length];
        for (int i = 0; i < titles.length; i++) {
            titles[i] = getString(CATEGORY_TITLE_RES[i]);
        }
        settingsTabs.setTabs(titles);
        settingsTabs.setSelectedTab(sLastCategory, false);
        settingsTabs.setOnTabSelectedListener((index, reselected) -> {
            if (reselected) {
                if (categoryPanels[index] instanceof android.widget.ScrollView) {
                    ((android.widget.ScrollView) categoryPanels[index]).smoothScrollTo(0, 0);
                }
                return;
            }
            switchCategory(index);
            View panel = categoryPanels[index];
            panel.animate().cancel();
            panel.setAlpha(0f);
            panel.setTranslationY(6f * getResources().getDisplayMetrics().density);
            panel.animate().alpha(1f).translationY(0f).withLayer().setDuration(120).start();
        });
        applyCategoryVisibility(sLastCategory);
    }

    private void applyCategoryVisibility(int catIdx) {
        currentCategory = catIdx;
        sLastCategory = catIdx;
        for (int i = 0; i < categoryPanels.length; i++) {
            View p = categoryPanels[i];
            p.animate().cancel();
            p.setLayerType(View.LAYER_TYPE_NONE, null);
            p.setVisibility((i == catIdx) ? View.VISIBLE : View.GONE);
        }
    }

    private void switchCategory(int catIdx) {
        applyCategoryVisibility(catIdx);
        if (pageEverShown) {
            ensureCategoryLoaded(catIdx);
        }
    }

    private void ensureCategoryLoaded(int catIdx) {
        if (catIdx < 0 || catIdx >= categoryLoaded.length) {
            return;
        }
        if (catIdx == CAT_SCREENSHOTS) {
            categoryLoaded[catIdx] = true;
            screenshotController.refresh();
            return;
        }
        if (categoryLoaded[catIdx]) {
            return;
        }
        categoryLoaded[catIdx] = true;
        if (catIdx == CAT_GAMEDATA) {
            gameDataController.refreshVerification();
            artworkCacheController.refresh();
        } else if (catIdx == CAT_HELP_ABOUT) {
            diagnosticsController.refresh();
            populateHelpAndAbout();
        }
    }

    private void selectDataSubTab(boolean showDlCache) {
        showingDlCacheSubTab = showDlCache;
        if (layout_data_sub_base != null) {
            layout_data_sub_base.setVisibility(showDlCache ? View.GONE : View.VISIBLE);
        }
        if (layout_data_sub_dlcache != null) {
            layout_data_sub_dlcache.setVisibility(showDlCache ? View.VISIBLE : View.GONE);
        }
        updateDataSubTabUI();
    }

    private void updateDataSubTabUI() {
        if (btn_data_sub_base == null || btn_data_sub_dlcache == null || !isAdded()) return;
        int accentColor = LauncherThemeManager.getAccentColor(requireContext());
        int colorOnAccent = LauncherThemeManager.getOnAccentColor(accentColor);
        int colorText = requireContext().getResources().getColor(R.color.launcher_text);

        boolean isBase = !showingDlCacheSubTab;
        btn_data_sub_base.setBackgroundResource(isBase ? R.drawable.launcher_btn_primary : R.drawable.launcher_btn_outline);
        btn_data_sub_base.setBackgroundTintList(isBase ? ColorStateList.valueOf(accentColor) : null);
        btn_data_sub_base.setTextColor(isBase ? colorOnAccent : colorText);

        btn_data_sub_dlcache.setBackgroundResource(!isBase ? R.drawable.launcher_btn_primary : R.drawable.launcher_btn_outline);
        btn_data_sub_dlcache.setBackgroundTintList(!isBase ? ColorStateList.valueOf(accentColor) : null);
        btn_data_sub_dlcache.setTextColor(!isBase ? colorOnAccent : colorText);
    }

    private void triggerManualUpdateCheck() {
        if (!(getActivity() instanceof AppCompatActivity)) return;
        setUpdateButtonsBusy(true);
        AppUpdateManager.checkManually((AppCompatActivity) getActivity(), () -> {
            if (isAdded()) {
                setUpdateButtonsBusy(false);
            }
        });
    }

    private void setUpdateButtonsBusy(boolean busy) {
        String label = busy ? I18n.tr("检查中...") : getString(R.string.settings_update_btn);
        if (btn_check_update_quick != null) {
            btn_check_update_quick.setEnabled(!busy);
            btn_check_update_quick.setText(label);
        }
        if (btn_check_update != null) {
            btn_check_update.setEnabled(!busy);
            btn_check_update.setText(label);
        }
    }

    private void syncThemeStateFromSavedColor() {
        int color = LauncherThemeManager.getAccentColor(requireContext());
        float[] hsv = new float[3];
        Color.colorToHSV(color, hsv);
        if (hsv[1] > 0.02f) {
            themeH = hsv[0];
        }
        themeS = hsv[1];
        themeV = Math.max(0.42f, hsv[2]);
        syncThemeControlsUI(color, true);
    }

    private void syncThemeControlsUI(int accentColor, boolean syncHexField) {
        syncingThemeControls = true;
        try {
            int hueDeg = Math.round(themeH) % 360;
            int satPct = Math.round(themeS * 100f);
            int valPct = Math.round(themeV * 100f);

            if (slider_theme_hue != null) slider_theme_hue.setValue(hueDeg);
            if (slider_theme_sat != null) slider_theme_sat.setValue(satPct);
            if (slider_theme_val != null) slider_theme_val.setValue(valPct);

            if (tv_theme_hue_val != null) tv_theme_hue_val.setText(hueDeg + "°");
            if (tv_theme_sat_val != null) tv_theme_sat_val.setText(satPct + "%");
            if (tv_theme_val_val != null) tv_theme_val_val.setText(valPct + "%");

            updateThemeGradients();
            updateThemePickerVisuals(accentColor);

            if (syncHexField && et_theme_hex != null && !et_theme_hex.hasFocus()) {
                et_theme_hex.setText(LauncherThemeManager.formatHex(accentColor));
            }
        } finally {
            syncingThemeControls = false;
        }
    }

    private void updateThemeGradients() {
        if (slider_theme_sat != null) {
            int satStart = Color.HSVToColor(new float[]{themeH, 0f, themeV});
            int satEnd = Color.HSVToColor(new float[]{themeH, 1f, themeV});
            slider_theme_sat.setTrackGradient(satStart, satEnd);
        }
        if (slider_theme_val != null) {
            int valStart = Color.HSVToColor(new float[]{themeH, themeS, 0.42f});
            int valEnd = Color.HSVToColor(new float[]{themeH, themeS, 1f});
            slider_theme_val.setTrackGradient(valStart, valEnd);
        }
    }

    private void updateThemePickerVisuals(int accentColor) {
        if (v_theme_swatch != null) {
            v_theme_swatch.setBackgroundTintList(ColorStateList.valueOf(accentColor));
        }
        int ar = Color.red(accentColor);
        int ag = Color.green(accentColor);
        int ab = Color.blue(accentColor);
        for (int i = 0; i < THEME_PRESETS.length; i++) {
            TextView btn = themePresetButtons[i];
            if (btn == null) continue;
            int presetColor = THEME_PRESETS[i][1];
            boolean matched = Math.abs(ar - Color.red(presetColor)) <= 6
                    && Math.abs(ag - Color.green(presetColor)) <= 6
                    && Math.abs(ab - Color.blue(presetColor)) <= 6;
            btn.setBackgroundResource(matched ? R.drawable.launcher_btn_primary : R.drawable.launcher_btn_outline);
            btn.setBackgroundTintList(matched ? ColorStateList.valueOf(presetColor) : null);
            btn.setTextColor(matched ? LauncherThemeManager.getOnAccentColor(presetColor) : presetColor);
        }
    }

    private void scheduleAccentColorCommit(int color) {
        pendingAccentColor = color;
        hasPendingAccentColor = true;
        if (!themeFrameScheduled && rootView != null) {
            themeFrameScheduled = true;
            rootView.postOnAnimation(() -> {
                themeFrameScheduled = false;
                if (isAdded() && hasPendingAccentColor) {
                    hasPendingAccentColor = false;
                    LauncherThemeManager.setAccentColor(requireContext(), pendingAccentColor);
                }
            });
        }
    }

    private void setupThemeListeners() {
        syncThemeStateFromSavedColor();

        for (int i = 0; i < THEME_PRESETS.length; i++) {
            TextView btn = themePresetButtons[i];
            final int presetColor = THEME_PRESETS[i][1];
            if (btn != null) {
                btn.setOnClickListener(v -> {
                    float[] hsv = new float[3];
                    Color.colorToHSV(presetColor, hsv);
                    if (hsv[1] > 0.02f) themeH = hsv[0];
                    themeS = hsv[1];
                    themeV = Math.max(0.42f, hsv[2]);
                    if (et_theme_hex != null) {
                        et_theme_hex.clearFocus();
                    }
                    syncThemeControlsUI(presetColor, true);
                    LauncherThemeManager.setAccentColor(requireContext(), presetColor);
                });
            }
        }

        GtaSaSliderView.OnChangeListener onHsvSliderChange = (slider, value, fromUser) -> {
            if (!fromUser || syncingThemeControls) return;
            if (slider == slider_theme_hue) {
                themeH = Math.round(value) % 360f;
                if (tv_theme_hue_val != null) tv_theme_hue_val.setText(Math.round(value) + "°");
            } else if (slider == slider_theme_sat) {
                themeS = Math.max(0f, Math.min(1f, value / 100f));
                if (tv_theme_sat_val != null) tv_theme_sat_val.setText(Math.round(value) + "%");
            } else if (slider == slider_theme_val) {
                themeV = Math.max(0.42f, Math.min(1f, value / 100f));
                if (tv_theme_val_val != null) tv_theme_val_val.setText(Math.round(value) + "%");
            }
            updateThemeGradients();
            int color = Color.HSVToColor(new float[]{themeH, themeS, themeV});
            if (et_theme_hex != null && !et_theme_hex.hasFocus()) {
                syncingThemeControls = true;
                et_theme_hex.setText(LauncherThemeManager.formatHex(color));
                syncingThemeControls = false;
            }
            scheduleAccentColorCommit(color);
        };

        if (slider_theme_hue != null) slider_theme_hue.addOnChangeListener(onHsvSliderChange);
        if (slider_theme_sat != null) slider_theme_sat.addOnChangeListener(onHsvSliderChange);
        if (slider_theme_val != null) slider_theme_val.addOnChangeListener(onHsvSliderChange);

        if (et_theme_hex != null) {
            et_theme_hex.addTextChangedListener(new TextWatcher() {
                @Override
                public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

                @Override
                public void onTextChanged(CharSequence s, int start, int before, int count) {}

                @Override
                public void afterTextChanged(Editable s) {
                    if (syncingThemeControls || updatingWidgets) return;
                    Integer parsed = LauncherThemeManager.parseHexColor(s.toString());
                    if (parsed != null) {
                        float[] hsv = new float[3];
                        Color.colorToHSV(parsed, hsv);
                        if (hsv[1] > 0.02f) themeH = hsv[0];
                        themeS = hsv[1];
                        themeV = Math.max(0.42f, hsv[2]);
                        syncThemeControlsUI(parsed, false);
                        LauncherThemeManager.setAccentColor(requireContext(), parsed);
                    }
                }
            });
            et_theme_hex.setOnEditorActionListener((tv, actionId, ev) -> {
                if (actionId == EditorInfo.IME_ACTION_DONE) {
                    tv.clearFocus();
                    syncThemeControlsUI(LauncherThemeManager.getAccentColor(requireContext()), true);
                }
                return false;
            });
            et_theme_hex.setOnFocusChangeListener((v, hasFocus) -> {
                if (!hasFocus && isAdded() && !syncingThemeControls) {
                    syncThemeControlsUI(LauncherThemeManager.getAccentColor(requireContext()), true);
                }
            });
        }
    }

    private void setupListeners(View view) {
        String versionLineText = String.format(Locale.US,
                I18n.tr("SA-MP Mobile 移动端联机客户端  ·  版本 v%s"),
                BuildConfig.VERSION_NAME);
        if (tv_general_version_line != null) {
            tv_general_version_line.setText(versionLineText);
        }
        if (btn_check_update_quick != null) {
            btn_check_update_quick.setOnClickListener(v -> triggerManualUpdateCheck());
        }
        if (btn_check_update != null) {
            btn_check_update.setOnClickListener(v -> triggerManualUpdateCheck());
        }

        if (btn_data_sub_base != null) {
            btn_data_sub_base.setOnClickListener(v -> selectDataSubTab(false));
        }
        if (btn_data_sub_dlcache != null) {
            btn_data_sub_dlcache.setOnClickListener(v -> selectDataSubTab(true));
        }

        et_settings_nickname.setText(ServerJoinProfileStore.get(requireContext())
                .getDefaultNickname(settings.getString("nick_name")));
        et_settings_nickname.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {}

            @Override
            public void afterTextChanged(Editable s) {
                if (updatingWidgets) return;
                String nick = s.toString().trim();
                if (!nick.isEmpty()) {
                    ServerJoinProfileStore.updateDefaultNickname(requireContext(), nick, false);
                    savePreference("nick_name", nick);
                }
            }
        });
        et_settings_nickname.setOnFocusChangeListener((v, hasFocus) -> {
            if (!hasFocus && isAdded() && !updatingWidgets) {
                String nick = et_settings_nickname.getText().toString().trim();
                if (!nick.isEmpty()) {
                    ServerJoinProfileStore.updateDefaultNickname(requireContext(), nick, true);
                }
            }
        });
        et_settings_nickname.setOnEditorActionListener((tv, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE && isAdded()) {
                String nick = tv.getText().toString().trim();
                if (!nick.isEmpty()) {
                    ServerJoinProfileStore.updateDefaultNickname(requireContext(), nick, true);
                }
            }
            return false;
        });

        // 启动器自定义背景壁纸与压暗遮罩
        View.OnClickListener openBackdropPicker = v ->
                backdropImagePicker.launch(new String[]{"image/*"});
        if (btn_backdrop_pick != null) {
            btn_backdrop_pick.setOnClickListener(openBackdropPicker);
        }
        if (fl_backdrop_preview != null) {
            fl_backdrop_preview.setOnClickListener(openBackdropPicker);
        }
        if (btn_backdrop_reset != null) {
            btn_backdrop_reset.setOnClickListener(v -> {
                LauncherBackdropManager.clearBackdrop(requireContext());
                updateBackdropPreviewUI();
                Toast.makeText(requireContext(), R.string.ui_settings_panel_multiplayer_040, Toast.LENGTH_SHORT).show();
            });
        }
        if (slider_backdrop_dim != null) {
            int savedDim = LauncherBackdropManager.getDimPercent(requireContext());
            slider_backdrop_dim.setValue(savedDim);
            if (tv_backdrop_dim_val != null) {
                tv_backdrop_dim_val.setText(savedDim + "%");
            }
            slider_backdrop_dim.addOnChangeListener((s, value, fromUser) -> {
                int dim = Math.round(value);
                if (tv_backdrop_dim_val != null) {
                    tv_backdrop_dim_val.setText(dim + "%");
                }
                if (fromUser && !updatingWidgets) {
                    LauncherBackdropManager.setDimPercent(requireContext(), dim);
                    if (v_backdrop_preview_scrim != null) {
                        v_backdrop_preview_scrim.setBackgroundColor(
                                LauncherBackdropManager.scrimColorForDimPercent(dim));
                    }
                }
            });
        }

        setupThemeListeners();

        bindStringOptionDropdown(samp_version, ClientSettings.SAMP_VERSIONS, "samp_version");
        bindStringOptionDropdown(charset, ClientSettings.CHARSETS, "charset");
        bindIntOptionDropdown(fps_limit, ClientSettings.FPS_LIMITS, "fps_limit", false);

        if (game_version_layout != null) {
            game_version_layout.setVisibility(View.GONE);
        }

        bindStringOptionDropdown(dropdown_aspect_ratio, ClientSettings.ASPECT_RATIOS, "aspect_ratio");
        bindIntOptionDropdown(dropdown_visual_fx, ClientSettings.VISUAL_FX_OPTIONS, "gta_visual_fx", true);
        bindIntOptionDropdown(dropdown_shadows, ClientSettings.SHADOWS_OPTIONS, "gta_shadows", true);
        bindIntOptionDropdown(dropdown_car_reflections, ClientSettings.CAR_REFL_OPTIONS, "gta_car_reflections", true);
        bindIntOptionDropdown(dropdown_traffic_mode, ClientSettings.TRAFFIC_OPTIONS, "gta_traffic_mode", false);
        bindIntOptionDropdown(dropdown_veh_cam_height, ClientSettings.VEH_CAM_OPTIONS, "veh_cam_height", false);
        bindIntOptionDropdown(dropdown_ped_cam_zoom, ClientSettings.PED_ZOOM_OPTIONS, "ped_cam_zoom", false);
        bindIntOptionDropdown(dropdown_radio_station, ClientSettings.RADIO_STATION_OPTIONS, "radio_station", false);
        bindStringOptionDropdown(dropdown_voice_mic_mode, ClientSettings.VOICE_MIC_MODES, "voice_mic_mode");
        bindStringOptionDropdown(dropdown_crosshair_style, ClientSettings.CROSSHAIR_STYLES, "crosshair_style");
        bindStringOptionDropdown(dropdown_font_family, ClientSettings.FONT_FAMILIES, "font_family");
        setupLanguageDropdown();

        // 四档画质预设
        btn_gfx_preset_low.setOnClickListener(v -> applyGraphicsPreset(0, 0, 0, 60, 40, I18n.tr("省电流畅")));
        btn_gfx_preset_med.setOnClickListener(v -> applyGraphicsPreset(1, 1, 1, 80, 60, I18n.tr("均衡标准")));
        btn_gfx_preset_high.setOnClickListener(v -> applyGraphicsPreset(2, 1, 2, 100, 75, I18n.tr("高清画质")));
        btn_gfx_preset_ultra.setOnClickListener(v -> applyGraphicsPreset(3, 2, 3, 100, 100, I18n.tr("极致画质")));

        // 重置聊天框布局
        view.findViewById(R.id.btn_reset_chat_layout).setOnClickListener(v -> {
            Map<String, Object> batch = new HashMap<>();
            batch.put("font_size", 25.0f);
            batch.put("chat_strings", 8);
            batch.put("chat_posx", 100);
            batch.put("chat_posy", 20);
            batch.put("chat_sizex", 360);
            batch.put("chat_sizey", 110);
            ClientSettings.updateBatchSync(requireContext(), batch);
            settings = ClientSettings.loadLauncher(requireContext());
            setWidgetsForSettings();
            Toast.makeText(requireContext(), I18n.tr("聊天窗口布局与字号已恢复默认"), Toast.LENGTH_SHORT).show();
        });

        // 截图模式切换
        btn_ss_mode_hud.setOnClickListener(v -> {
            savePreference("screenshot_mode", ClientSettings.SCREENSHOT_MODE_HUD);
            updateScreenshotModeUI();
            Toast.makeText(requireContext(), I18n.tr("已设为：含界面与聊天"), Toast.LENGTH_SHORT).show();
        });
        btn_ss_mode_game.setOnClickListener(v -> {
            savePreference("screenshot_mode", ClientSettings.SCREENSHOT_MODE_GAME);
            updateScreenshotModeUI();
            Toast.makeText(requireContext(), I18n.tr("已设为：仅游戏画面"), Toast.LENGTH_SHORT).show();
        });
        view.findViewById(R.id.btn_ss_refresh).setOnClickListener(v -> screenshotController.refresh());
        view.findViewById(R.id.btn_ss_clear_all).setOnClickListener(v -> screenshotController.confirmClear());

        // 诊断与反馈操作按钮
        view.findViewById(R.id.btn_log_refresh).setOnClickListener(v -> {
            diagnosticsController.refresh();
            Toast.makeText(requireContext(), I18n.tr("运行状态检测已刷新"), Toast.LENGTH_SHORT).show();
        });
        view.findViewById(R.id.btn_log_copy_report).setOnClickListener(v -> diagnosticsController.copyReport());
        view.findViewById(R.id.btn_log_share).setOnClickListener(v -> diagnosticsController.shareLogFile());
        view.findViewById(R.id.btn_log_clear).setOnClickListener(v -> diagnosticsController.confirmClearLogs());

        setupSwitchListeners();
        setupRestoreButton();
        setupChatButtons();
        setupSliders();
        updateGraphicsPresetUI();
        updateScreenshotModeUI();
        updateDataSubTabUI();
    }

    private void setupLanguageDropdown() {
        if (dropdown_app_language == null) return;
        final String[] labels = {"中文", "English"};
        final String[] ids = {LocaleManager.LANG_ZH, LocaleManager.LANG_EN};
        dropdown_app_language.setAdapter(createDropdownAdapter(labels));
        dropdown_app_language.setThreshold(0);
        String current = LocaleManager.currentLanguage(requireContext());
        dropdown_app_language.setText(LocaleManager.LANG_ZH.equals(current) ? labels[0] : labels[1], false);
        dropdown_app_language.setOnClickListener(v -> dropdown_app_language.showDropDown());
        dropdown_app_language.setOnItemClickListener((av, v, i, l) -> {
            if (i < 0 || i >= ids.length || ids[i].equals(current)) return;
            LocaleManager.setLanguage(requireContext(), ids[i]);
            requireActivity().recreate();
        });
    }

    ArrayAdapter<String> createDropdownAdapter(final String[] items) {
        return new ArrayAdapter<String>(requireContext(), R.layout.layout_setting_version, new ArrayList<>(Arrays.asList(items))) {
            private final Filter noOpFilter = new Filter() {
                @Override
                protected FilterResults performFiltering(CharSequence constraint) {
                    FilterResults results = new FilterResults();
                    results.values = Arrays.asList(items);
                    results.count = items.length;
                    return results;
                }

                @Override
                protected void publishResults(CharSequence constraint, FilterResults results) {
                    clear();
                    addAll(items);
                    notifyDataSetChanged();
                }
            };

            @NonNull
            @Override
            public Filter getFilter() {
                return noOpFilter;
            }
        };
    }

    private void bindStringOptionDropdown(GtaOptionView view, ClientSettings.StringOption[] options, String key) {
        if (view == null) return;
        ArrayAdapter<String> adapter = createDropdownAdapter(ClientSettings.labelsOf(options));
        view.setAdapter(adapter);
        view.setThreshold(0);
        view.setText(ClientSettings.labelForStringOption(options, settings.getString(key)), false);
        view.setOnClickListener(v -> view.showDropDown());
        view.setOnItemClickListener((av, v, i, l) -> {
            if (i >= 0 && i < options.length) {
                savePreference(key, options[i].id);
            }
        });
    }

    private void bindIntOptionDropdown(GtaOptionView view, ClientSettings.IntOption[] options, String key, boolean syncPreset) {
        if (view == null) return;
        ArrayAdapter<String> adapter = createDropdownAdapter(ClientSettings.labelsOf(options));
        view.setAdapter(adapter);
        view.setThreshold(0);
        view.setText(ClientSettings.labelForIntOption(options, settings.getInt(key)), false);
        view.setOnClickListener(v -> view.showDropDown());
        view.setOnItemClickListener((av, v, i, l) -> {
            if (i >= 0 && i < options.length) {
                savePreference(key, options[i].value);
                if (syncPreset) {
                    updateGraphicsPresetUI();
                }
            }
        });
    }

    private void applyGraphicsPreset(int vfx, int shadows, int carRefl, int res, int dd, String label) {
        Map<String, Object> batch = new HashMap<>();
        batch.put("gta_visual_fx", vfx);
        batch.put("gta_shadows", shadows);
        batch.put("gta_car_reflections", carRefl);
        batch.put("gta_resolution", res);
        batch.put("gta_draw_distance", dd);
        ClientSettings.updateBatchSync(requireContext(), batch);
        settings = ClientSettings.loadLauncher(requireContext());
        setWidgetsForSettings();
        Toast.makeText(requireContext(), I18n.tr("已应用画质预设：") + label, Toast.LENGTH_SHORT).show();
    }

    private void updateGraphicsPresetUI() {
        if (btn_gfx_preset_low == null || !isAdded()) return;
        int vfx = settings.getInt("gta_visual_fx");
        int shd = settings.getInt("gta_shadows");
        int refl = settings.getInt("gta_car_reflections");
        int res = settings.getInt("gta_resolution");
        int dd = settings.getInt("gta_draw_distance");

        int activePreset = -1;
        if (vfx == 0 && shd == 0 && refl == 0 && res == 60 && dd == 40) activePreset = 0;
        else if (vfx == 1 && shd == 1 && refl == 1 && res == 80 && dd == 60) activePreset = 1;
        else if (vfx == 2 && shd == 1 && refl == 2 && res == 100 && dd == 75) activePreset = 2;
        else if (vfx == 3 && shd == 2 && refl == 3 && res == 100 && dd == 100) activePreset = 3;

        TextView[] btns = {btn_gfx_preset_low, btn_gfx_preset_med, btn_gfx_preset_high, btn_gfx_preset_ultra};
        int accentColor = LauncherThemeManager.getAccentColor(requireContext());
        int colorOnAccent = LauncherThemeManager.getOnAccentColor(accentColor);
        int colorText = requireContext().getResources().getColor(R.color.launcher_text);

        for (int i = 0; i < btns.length; i++) {
            boolean selected = (i == activePreset);
            btns[i].setBackgroundResource(selected ? R.drawable.launcher_btn_primary : R.drawable.launcher_btn_outline);
            btns[i].setBackgroundTintList(selected ? ColorStateList.valueOf(accentColor) : null);
            btns[i].setTextColor(selected ? colorOnAccent : colorText);
        }
    }

    private void setupSliders() {
        bindSlider(font_size_slider, font_size_value, "font_size", true, "", false);
        bindSlider(chatposx_slider, chatposx_value, "chat_posx", false, "", false);
        bindSlider(chatposy_slider, chatposy_value, "chat_posy", false, "", false);
        bindSlider(chatsizex_slider, chatsizex_value, "chat_sizex", false, "", false);
        bindSlider(chatsizey_slider, chatsizey_value, "chat_sizey", false, "", false);

        bindSlider(slider_resolution, tv_resolution_val, "gta_resolution", false, "%", true);
        bindSlider(slider_draw_distance, tv_draw_distance_val, "gta_draw_distance", false, "%", true);
        bindSlider(slider_brightness, tv_brightness_val, "gta_brightness", false, "%", false);

        bindSlider(slider_cam_sens_x, tv_cam_sens_x_val, "cam_sens_x", false, "%", false);
        bindSlider(slider_cam_sens_y, tv_cam_sens_y_val, "cam_sens_y", false, "%", false);
        bindSlider(slider_cam_sens_foot, tv_cam_sens_foot_val, "cam_sens_foot", false, "%", false);
        bindSlider(slider_cam_sens_veh, tv_cam_sens_veh_val, "cam_sens_veh", false, "%", false);
        bindSlider(slider_cam_sens_aim, tv_cam_sens_aim_val, "cam_sens_aim", false, "%", false);

        bindSlider(slider_sfx_volume, tv_sfx_volume_val, "sfx_volume", false, "%", false);
        bindSlider(slider_music_volume, tv_music_volume_val, "music_volume", false, "%", false);
        bindSlider(slider_voice_volume, tv_voice_volume_val, "voice_volume", false, "%", false);
        bindSlider(slider_voice_mic_volume, tv_voice_mic_volume_val, "voice_mic_volume", false, "%", false);
        bindSlider(slider_voice_btn_size, tv_voice_btn_size_val, "voice_btn_size", false, "%", false);

        bindSlider(slider_nametag_size, tv_nametag_size_val, "nametag_size", false, "%", false);
        bindSlider(slider_textlabel_size, tv_textlabel_size_val, "textlabel_size", false, "%", false);
    }

    private void bindSlider(GtaSaSliderView slider, TextView valueView, String key,
                            boolean asFloat, String suffix, boolean syncPreset) {
        if (slider == null || valueView == null) return;
        slider.clearOnChangeListeners();
        slider.addOnChangeListener((s, value, fromUser) -> {
            valueView.setText(Math.round(value) + suffix);
            if (fromUser && !updatingWidgets) {
                if (asFloat) savePreference(key, value);
                else savePreference(key, Math.round(value));
                if (syncPreset) {
                    updateGraphicsPresetUI();
                }
            }
        });
        syncSlider(slider, valueView, key, asFloat, suffix);
    }

    private void syncSlider(GtaSaSliderView slider, TextView valueView, String key, boolean asFloat, String suffix) {
        if (slider == null || valueView == null) return;
        float current = asFloat ? settings.getFloat(key) : settings.getInt(key);
        float clamped = Math.min(Math.max(current, slider.getValueFrom()), slider.getValueTo());
        float step = slider.getStepSize();
        if (step > 0) {
            clamped = slider.getValueFrom() + Math.round((clamped - slider.getValueFrom()) / step) * step;
            clamped = Math.min(Math.max(clamped, slider.getValueFrom()), slider.getValueTo());
        }
        slider.setValue(clamped);
        valueView.setText(Math.round(clamped) + suffix);
    }

    private Map<CompoundButton, String> buildSwitchMap() {
        Map<CompoundButton, String> map = new HashMap<>();
        map.put(systemkeyboard, "system_keyboard");
        map.put(timestamp, "timestamp");
        map.put(fullscreen, "fullscreen");
        map.put(displayfps, "display_fps");
        map.put(voice, "voice_chat");
        map.put(headmove_switch, "head_move");
        map.put(switch_invert_look, "invert_look");
        map.put(switch_auto_climb, "auto_climb");
        map.put(switch_frame_limiter, "frame_limiter");
        map.put(switch_free_cam, "free_cam");
        map.put(switch_first_person_look, "first_person_look");
        map.put(switch_vibration, "vibration");
        map.put(switch_radio_autotune, "radio_autotune");
        map.put(switch_km_enabled, "km_enabled");
        map.put(switch_joypad_invert_x, "joypad_invert_x");
        map.put(switch_joypad_invert_y, "joypad_invert_y");
        map.put(switch_voice_mic_enable, "voice_mic_enable");
        map.put(switch_voice_speaker_list, "voice_speaker_list");
        map.put(switch_voice_balancer, "voice_balancer");
        map.put(switch_voice_filter, "voice_filter");
        map.put(switch_show_gta_hud, "show_gta_hud");
        map.put(switch_show_radar, "show_radar");
        map.put(switch_radar_tap_map, "radar_tap_map");
        map.put(switch_show_nametag_weapon, "show_nametag_weapon");
        map.put(switch_show_death_window, "show_death_window");
        map.put(switch_show_nametags, "show_nametags");
        map.put(switch_gta_subtitles, "gta_subtitles");
        map.put(switch_chat_shadow, "chat_shadow");
        return map;
    }

    private void setupSwitchListeners() {
        for (Map.Entry<CompoundButton, String> entry : buildSwitchMap().entrySet()) {
            setupSwitch(entry.getKey(), entry.getValue());
        }
    }

    private void setupSwitch(CompoundButton switchButton, String key) {
        if (switchButton == null) return;
        switchButton.setOnCheckedChangeListener(null);
        switchButton.setChecked(settings.getBoolean(key));
        switchButton.setOnCheckedChangeListener((buttonView, isChecked) -> {
            if (!updatingWidgets) {
                savePreference(key, isChecked);
            }
        });
    }

    private void setupRestoreButton() {
        restore_button.setOnClickListener(v -> showAlertDialog(I18n.tr("确定要将所有联机、画面、镜头、操作、音频与界面设置恢复为默认值吗？"), (dialog, which) -> {
            settings = ClientSettings.resetDefaults(requireContext());
            themeH = 38f;
            LauncherThemeManager.resetDefaults(requireContext());
            LauncherBackdropManager.resetDefaults(requireContext());
            setWidgetsForSettings();
            Toast.makeText(requireContext(), I18n.tr("已恢复全部默认设置"), Toast.LENGTH_SHORT).show();
            dialog.dismiss();
        }, (dialog, which) -> dialog.dismiss()));
    }

    private void importCustomBackdrop(Uri uri) {
        Context appCtx = requireContext().getApplicationContext();
        ioExecutor.execute(() -> {
            try {
                LauncherBackdropManager.importFromUri(appCtx, uri);
                if (getActivity() != null && isAdded()) {
                    requireActivity().runOnUiThread(() -> {
                        if (!isAdded()) return;
                        updateBackdropPreviewUI();
                        Toast.makeText(requireContext(), R.string.ui_settings_panel_multiplayer_039, Toast.LENGTH_SHORT).show();
                    });
                }
            } catch (Throwable e) {
                if (getActivity() != null && isAdded()) {
                    requireActivity().runOnUiThread(() -> {
                        if (!isAdded()) return;
                        Toast.makeText(requireContext(), R.string.ui_settings_panel_multiplayer_041, Toast.LENGTH_LONG).show();
                    });
                }
            }
        });
    }

    private void updateBackdropPreviewUI() {
        if (!isAdded() || rootView == null) return;
        Context ctx = requireContext();
        boolean hasCustom = LauncherBackdropManager.hasCustomBackdrop(ctx);
        int dim = LauncherBackdropManager.getDimPercent(ctx);
        LauncherBackdropManager.applyToViews(ctx, iv_backdrop_preview, v_backdrop_preview_scrim);
        if (tv_backdrop_status != null) {
            tv_backdrop_status.setText(hasCustom
                    ? R.string.ui_settings_panel_multiplayer_038
                    : R.string.ui_settings_panel_multiplayer_034);
        }
        if (btn_backdrop_reset != null) {
            btn_backdrop_reset.setVisibility(hasCustom ? View.VISIBLE : View.GONE);
        }
        if (slider_backdrop_dim != null) {
            slider_backdrop_dim.setValue(dim);
        }
        if (tv_backdrop_dim_val != null) {
            tv_backdrop_dim_val.setText(dim + "%");
        }
    }

    private void setupChatButtons() {
        chat_minus.setOnClickListener(v -> adjustChatStrings(-1));
        chat_plus.setOnClickListener(v -> adjustChatStrings(1));
    }

    private void adjustChatStrings(int delta) {
        int currentValue = settings.getInt("chat_strings");
        int newValue = currentValue + delta;
        if (newValue < 5 || newValue > 20) return;

        chat_strings.setText(String.valueOf(newValue));
        savePreference("chat_strings", newValue);
    }

    private void setWidgetsForSettings() {
        updatingWidgets = true;
        try {
            et_settings_nickname.setText(ServerJoinProfileStore.get(requireContext())
                    .getDefaultNickname(settings.getString("nick_name")));

            for (Map.Entry<CompoundButton, String> entry : buildSwitchMap().entrySet()) {
                if (entry.getKey() != null) {
                    entry.getKey().setChecked(settings.getBoolean(entry.getValue()));
                }
            }
            chat_strings.setText(String.valueOf(settings.getInt("chat_strings")));

            syncThemeStateFromSavedColor();
            updateBackdropPreviewUI();

            samp_version.setText(ClientSettings.labelForStringOption(ClientSettings.SAMP_VERSIONS, settings.getString("samp_version")), false);
            charset.setText(ClientSettings.labelForStringOption(ClientSettings.CHARSETS, settings.getString("charset")), false);
            fps_limit.setText(ClientSettings.labelForIntOption(ClientSettings.FPS_LIMITS, settings.getInt("fps_limit")), false);

            setStringDropdownText(dropdown_aspect_ratio, ClientSettings.ASPECT_RATIOS, "aspect_ratio");
            setIntDropdownText(dropdown_visual_fx, ClientSettings.VISUAL_FX_OPTIONS, "gta_visual_fx");
            setIntDropdownText(dropdown_shadows, ClientSettings.SHADOWS_OPTIONS, "gta_shadows");
            setIntDropdownText(dropdown_car_reflections, ClientSettings.CAR_REFL_OPTIONS, "gta_car_reflections");
            setIntDropdownText(dropdown_traffic_mode, ClientSettings.TRAFFIC_OPTIONS, "gta_traffic_mode");
            setIntDropdownText(dropdown_ped_cam_zoom, ClientSettings.PED_ZOOM_OPTIONS, "ped_cam_zoom");
            setIntDropdownText(dropdown_veh_cam_height, ClientSettings.VEH_CAM_OPTIONS, "veh_cam_height");
            setIntDropdownText(dropdown_radio_station, ClientSettings.RADIO_STATION_OPTIONS, "radio_station");
            setStringDropdownText(dropdown_voice_mic_mode, ClientSettings.VOICE_MIC_MODES, "voice_mic_mode");
            setStringDropdownText(dropdown_crosshair_style, ClientSettings.CROSSHAIR_STYLES, "crosshair_style");
            setStringDropdownText(dropdown_font_family, ClientSettings.FONT_FAMILIES, "font_family");

            syncSlider(font_size_slider, font_size_value, "font_size", true, "");
            syncSlider(chatposx_slider, chatposx_value, "chat_posx", false, "");
            syncSlider(chatposy_slider, chatposy_value, "chat_posy", false, "");
            syncSlider(chatsizex_slider, chatsizex_value, "chat_sizex", false, "");
            syncSlider(chatsizey_slider, chatsizey_value, "chat_sizey", false, "");

            syncSlider(slider_resolution, tv_resolution_val, "gta_resolution", false, "%");
            syncSlider(slider_draw_distance, tv_draw_distance_val, "gta_draw_distance", false, "%");
            syncSlider(slider_brightness, tv_brightness_val, "gta_brightness", false, "%");

            syncSlider(slider_cam_sens_x, tv_cam_sens_x_val, "cam_sens_x", false, "%");
            syncSlider(slider_cam_sens_y, tv_cam_sens_y_val, "cam_sens_y", false, "%");
            syncSlider(slider_cam_sens_foot, tv_cam_sens_foot_val, "cam_sens_foot", false, "%");
            syncSlider(slider_cam_sens_veh, tv_cam_sens_veh_val, "cam_sens_veh", false, "%");
            syncSlider(slider_cam_sens_aim, tv_cam_sens_aim_val, "cam_sens_aim", false, "%");

            syncSlider(slider_sfx_volume, tv_sfx_volume_val, "sfx_volume", false, "%");
            syncSlider(slider_music_volume, tv_music_volume_val, "music_volume", false, "%");
            syncSlider(slider_voice_volume, tv_voice_volume_val, "voice_volume", false, "%");
            syncSlider(slider_voice_mic_volume, tv_voice_mic_volume_val, "voice_mic_volume", false, "%");
            syncSlider(slider_voice_btn_size, tv_voice_btn_size_val, "voice_btn_size", false, "%");

            syncSlider(slider_nametag_size, tv_nametag_size_val, "nametag_size", false, "%");
            syncSlider(slider_textlabel_size, tv_textlabel_size_val, "textlabel_size", false, "%");

            updateGraphicsPresetUI();
            updateScreenshotModeUI();
            updateDataSubTabUI();
        } finally {
            updatingWidgets = false;
        }
    }

    private void setStringDropdownText(GtaOptionView view, ClientSettings.StringOption[] options, String key) {
        if (view == null) return;
        view.setText(ClientSettings.labelForStringOption(options, settings.getString(key)), false);
    }

    private void setIntDropdownText(GtaOptionView view, ClientSettings.IntOption[] options, String key) {
        if (view == null) return;
        view.setText(ClientSettings.labelForIntOption(options, settings.getInt(key)), false);
    }

    private void updateScreenshotModeUI() {
        if (btn_ss_mode_hud == null || btn_ss_mode_game == null || !isAdded()) return;
        String mode = settings.getString("screenshot_mode");
        int accentColor = LauncherThemeManager.getAccentColor(requireContext());
        int colorOnAccent = LauncherThemeManager.getOnAccentColor(accentColor);
        int colorText = requireContext().getResources().getColor(R.color.launcher_text);

        boolean isHud = !ClientSettings.SCREENSHOT_MODE_GAME.equalsIgnoreCase(mode);
        btn_ss_mode_hud.setBackgroundResource(isHud ? R.drawable.launcher_btn_primary : R.drawable.launcher_btn_outline);
        btn_ss_mode_hud.setBackgroundTintList(isHud ? ColorStateList.valueOf(accentColor) : null);
        btn_ss_mode_hud.setTextColor(isHud ? colorOnAccent : colorText);

        btn_ss_mode_game.setBackgroundResource(!isHud ? R.drawable.launcher_btn_primary : R.drawable.launcher_btn_outline);
        btn_ss_mode_game.setBackgroundTintList(!isHud ? ColorStateList.valueOf(accentColor) : null);
        btn_ss_mode_game.setTextColor(!isHud ? colorOnAccent : colorText);
    }

    // ════════════════════════════════════════════════════════════════════════
    //  帮助与关于
    // ════════════════════════════════════════════════════════════════════════

    private void populateHelpAndAbout() {
        tv_help_mods_body.setText(
                I18n.tr("• 模组开关：在启动器左侧「模组」页统一启用或停用 Modloader、CLEO、MonetLoader 与 AML 插件。\n")
                + I18n.tr("• 模型与贴图：将含 .dff / .txd / 音效的文件夹放入 modloader/ 目录即可免改包生效。\n")
                + I18n.tr("• Lua 脚本：将 .lua 放入 monetloader/ 目录并在「模组」页开启脚本加载器。\n")
                + I18n.tr("• 闪退排查：优先关闭最近新增模组，或点击上方「复制故障报告」发送排查。"));

        tv_help_faq_body.setText(
                I18n.tr("• 自定义按键与摇杆：进入游戏后点顶部工具栏「HUD」（或输入 /hudedit）自由拖拽缩放按键、摇杆区与组合键。\n")
                + I18n.tr("• 中文乱码：在「联机常规」中将文字编码切换为 GBK 或 UTF-8。\n")
                + I18n.tr("• 纯净截图：在「截图相册」设为「仅游戏画面」，或局内输入 /ss game。"));

        tv_help_commands.setText(
                I18n.tr("/hudedit        打开触控按键与摇杆实时编辑器\n")
                + I18n.tr("/freecam        开关自由镜头（视角不自动回正）\n")
                + I18n.tr("/ss [game]      保存截图（加 game 隐藏全部界面）\n")
                + I18n.tr("/pagesize 5-20  修改聊天显示行数\n")
                + I18n.tr("/timestamp      开关聊天时间前缀\n")
                + I18n.tr("/clearmychat    清空当前聊天记录\n")
                + I18n.tr("/dl  /dw        开关载具调试信息 / 击杀通报\n")
                + I18n.tr("/save [备注]    记录当前坐标到 savedpositions.txt\n")
                + I18n.tr("/q 或 /quit     断开连接并退出游戏"));

        tv_about_version_line.setText(String.format(Locale.US,
                I18n.tr("SA-MP Mobile 移动端联机客户端  ·  版本 v%s"),
                BuildConfig.VERSION_NAME));

        tv_about_summary.setText(
                I18n.tr("支持 SA-MP 0.3.7 / 0.3.DL 与 open.mp 联机协议 · 基于 Alyn SA-MP Mobile 二次开发，致谢 AML / MonetLoader / CLEO 等开源项目。"));
    }

    // ════════════════════════════════════════════════════════════════════════
    //  通用工具方法
    // ════════════════════════════════════════════════════════════════════════

    void shareFile(File file, String mimeType, String chooserTitle) {
        if (file == null || !file.exists()) {
            Toast.makeText(requireContext(), I18n.tr("文件不存在"), Toast.LENGTH_SHORT).show();
            return;
        }
        try {
            Uri uri = FileProvider.getUriForFile(requireContext(),
                    requireContext().getPackageName() + ".provider", file);
            Intent intent = new Intent(Intent.ACTION_SEND);
            intent.setType(mimeType);
            intent.putExtra(Intent.EXTRA_STREAM, uri);
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivity(Intent.createChooser(intent, chooserTitle));
        } catch (Exception e) {
            Toast.makeText(requireContext(), I18n.tr("分享失败: ") + e.getMessage(), Toast.LENGTH_SHORT).show();
        }
    }

    void copyTextToClipboard(String label, String text) {
        ClipboardManager cm = (ClipboardManager) requireContext().getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) {
            cm.setPrimaryClip(ClipData.newPlainText(label, text));
        }
    }

    private void savePreference(String key, Object value) {
        settings.put(key, value);
        ClientSettings.setAsync(requireContext(), key, value);
        boundSettingsGen = ClientSettings.currentGeneration();
    }

    void showAlertDialog(String message, DialogInterface.OnClickListener positiveListener, DialogInterface.OnClickListener negativeListener) {
        new AlertDialog.Builder(requireActivity())
                .setTitle(I18n.tr("提示"))
                .setMessage(message)
                .setPositiveButton(I18n.tr("确定"), positiveListener)
                .setNegativeButton(I18n.tr("取消"), negativeListener)
                .show();
    }
}
