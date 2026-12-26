package dev.deskmate.client;

import android.content.Context;
import android.content.SharedPreferences;

/**
 * SharedPreferences persistence wrapper for Vibe Coding settings.
 */
final class VibeCodingStore {
    private static final String PREFS_NAME = "deskmate_prefs";
    private static final String KEY_SETTINGS_JSON = "vibe_coding_settings_json_v1";

    private VibeCodingStore() {}

    static VibeCodingModel.Settings load(Context context) {
        if (context == null) {
            return VibeCodingModel.Settings.defaults();
        }
        final SharedPreferences prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        return VibeCodingModel.parseSettings(prefs.getString(KEY_SETTINGS_JSON, ""));
    }

    static void save(Context context, VibeCodingModel.Settings settings) {
        if (context == null || settings == null) {
            return;
        }
        final SharedPreferences prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        prefs.edit().putString(KEY_SETTINGS_JSON, VibeCodingModel.serializeSettings(settings)).apply();
    }
}
