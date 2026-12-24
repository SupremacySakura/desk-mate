package dev.deskmate.client;

import android.app.Activity;
import android.app.Dialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.util.List;

/**
 * Pure Android Framework Oink-styled custom dialogs and rounded input widgets,
 * replacing all native system dialogs and underlined EditText across the app.
 */
final class StudioDialogs {
    interface StringCallback {
        void onSubmit(String value);
    }

    interface ManualConnectCallback {
        void onSubmit(String ip, int port, String pin);
    }

    interface ProbeResultListener {
        void onResult(LanClientPolicy.LanHostEntry host);
    }

    interface ProbeGate {
        boolean isDialogShowing();
        String getCurrentIp();
    }

    interface ProbeHostCallback {
        void onProbe(long token, String ip, ProbeGate gate, ProbeResultListener listener);
    }

    interface ResolutionCallback {
        void onSubmit(int width, int height);
    }

    static final class OptionItem {
        final String label;
        final boolean danger;
        final Runnable onTap;

        OptionItem(String label, boolean danger, Runnable onTap) {
            this.label = label;
            this.danger = danger;
            this.onTap = onTap;
        }
    }

    private StudioDialogs() {}

    /**
     * Custom 6-digit PIN code input: 6 equal-width rounded boxes (50dp tall,
     * 12dp radius, 8dp gap) backed by a transparent numeric EditText supporting
     * per-digit entry, backspace, and 6-digit paste.
     */
    static final class PinCodeInputView extends FrameLayout {
        private static final int PIN_LEN = 6;
        private final StudioDrawables.Palette palette;
        private final TextView[] cells = new TextView[PIN_LEN];
        private final EditText hiddenInput;
        private boolean updatingText;
        private Runnable onDoneListener;

        PinCodeInputView(Context context, StudioDrawables.Palette palette) {
            super(context);
            this.palette = palette;

            final LinearLayout boxRow = new LinearLayout(context);
            boxRow.setOrientation(LinearLayout.HORIZONTAL);
            boxRow.setGravity(Gravity.CENTER_VERTICAL);
            final int cellHeight = UiModels.dp(context, 50f);
            final int gapPx = UiModels.dp(context, 8f);
            for (int i = 0; i < PIN_LEN; i++) {
                final TextView cell = new TextView(context);
                cell.setGravity(Gravity.CENTER);
                cell.setTextSize(TypedValue.COMPLEX_UNIT_SP, 22f);
                cell.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
                cell.setFontFeatureSettings("tnum");
                cell.setTextColor(palette.ink);
                cell.setSingleLine(true);
                final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, cellHeight, 1f);
                if (i + 1 < PIN_LEN) {
                    lp.rightMargin = gapPx;
                }
                boxRow.addView(cell, lp);
                cells[i] = cell;
            }
            addView(boxRow, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, cellHeight));

            hiddenInput = new EditText(context);
            hiddenInput.setBackground(null);
            hiddenInput.setCursorVisible(false);
            hiddenInput.setTextColor(Color.TRANSPARENT);
            hiddenInput.setHighlightColor(Color.TRANSPARENT);
            hiddenInput.setAlpha(0.01f);
            hiddenInput.setInputType(InputType.TYPE_CLASS_NUMBER);
            hiddenInput.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
            hiddenInput.setSingleLine(true);
            hiddenInput.setFilters(new InputFilter[] { new InputFilter.LengthFilter(16) });
            hiddenInput.addTextChangedListener(new TextWatcher() {
                @Override
                public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

                @Override
                public void onTextChanged(CharSequence s, int start, int before, int count) {}

                @Override
                public void afterTextChanged(Editable s) {
                    if (updatingText) {
                        return;
                    }
                    final String raw = s != null ? s.toString() : "";
                    final StringBuilder digits = new StringBuilder(PIN_LEN);
                    for (int i = 0; i < raw.length() && digits.length() < PIN_LEN; i++) {
                        final char ch = raw.charAt(i);
                        if (ch >= '0' && ch <= '9') {
                            digits.append(ch);
                        }
                    }
                    final String clean = digits.toString();
                    if (!clean.equals(raw)) {
                        updatingText = true;
                        hiddenInput.setText(clean);
                        hiddenInput.setSelection(clean.length());
                        updatingText = false;
                    }
                    refreshCells();
                }
            });
            hiddenInput.setOnFocusChangeListener((v, hasFocus) -> {
                if (hasFocus) {
                    hiddenInput.setSelection(hiddenInput.getText().length());
                }
                refreshCells();
            });
            hiddenInput.setOnEditorActionListener((v, actionId, event) -> {
                if (actionId == EditorInfo.IME_ACTION_DONE && onDoneListener != null) {
                    onDoneListener.run();
                    return true;
                }
                return false;
            });
            addView(hiddenInput, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, cellHeight));

            setOnClickListener(v -> focusAndShowKeyboard(context));
            refreshCells();
        }

        void setOnDoneListener(Runnable listener) {
            this.onDoneListener = listener;
        }

        String getCode() {
            return hiddenInput.getText() != null ? hiddenInput.getText().toString().trim() : "";
        }

        void setCode(String code) {
            hiddenInput.setText(code != null ? code : "");
            hiddenInput.setSelection(hiddenInput.getText().length());
            refreshCells();
        }

        void focusAndShowKeyboard(Context context) {
            hiddenInput.requestFocus();
            hiddenInput.setSelection(hiddenInput.getText().length());
            refreshCells();
            hiddenInput.post(() -> {
                final InputMethodManager imm =
                    (InputMethodManager) context.getSystemService(Context.INPUT_METHOD_SERVICE);
                if (imm != null) {
                    imm.showSoftInput(hiddenInput, InputMethodManager.SHOW_IMPLICIT);
                }
            });
        }

        private void refreshCells() {
            final String code = getCode();
            final boolean focused = hiddenInput.hasFocus();
            final int activeIdx = focused ? Math.min(code.length(), PIN_LEN - 1) : -1;
            for (int i = 0; i < PIN_LEN; i++) {
                final TextView cell = cells[i];
                final boolean hasDigit = i < code.length();
                cell.setText(hasDigit ? String.valueOf(code.charAt(i)) : "");
                final boolean isActive = (i == activeIdx);
                cell.setBackground(StudioDrawables.card(
                    getContext(),
                    isActive ? palette.accentSoft : palette.subtle,
                    isActive ? palette.accent : palette.hairline,
                    12f,
                    isActive ? 1.8f : 1.0f));
            }
        }
    }

    private static final class DialogShell {
        final Dialog dialog;
        final LinearLayout card;

        DialogShell(Dialog dialog, LinearLayout card) {
            this.dialog = dialog;
            this.card = card;
        }
    }

    private static DialogShell createDialogShell(Activity activity,
                                                 StudioDrawables.Palette palette,
                                                 String titleText,
                                                 String subtitleText) {
        final Dialog dialog = new Dialog(activity);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setCanceledOnTouchOutside(true);

        final LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        final int padH = UiModels.dp(activity, 20f);
        final int padV = UiModels.dp(activity, 20f);
        card.setPadding(padH, padV, padH, padV);
        card.setBackground(StudioDrawables.card(
            activity, palette.surface, palette.hairline, 22f, 1.0f));

        if (!TextUtils.isEmpty(titleText)) {
            final TextView title = new TextView(activity);
            title.setText(titleText);
            title.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17.5f);
            title.setTypeface(Typeface.DEFAULT_BOLD);
            title.setTextColor(palette.ink);
            card.addView(title, UiModels.bottomMarginLp(
                activity, TextUtils.isEmpty(subtitleText) ? 14f : 6f));
        }

        if (!TextUtils.isEmpty(subtitleText)) {
            final TextView sub = new TextView(activity);
            sub.setText(subtitleText);
            sub.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f);
            sub.setTextColor(palette.inkSecondary);
            sub.setLineSpacing(UiModels.dp(activity, 2f), 1.0f);
            card.addView(sub, UiModels.bottomMarginLp(activity, 16f));
        }

        dialog.setContentView(card);
        final Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            final WindowManager.LayoutParams lp = window.getAttributes();
            lp.dimAmount = 0.48f;
            lp.gravity = Gravity.CENTER;
            final int screenW = activity.getResources().getDisplayMetrics().widthPixels;
            lp.width = Math.min(screenW - UiModels.dp(activity, 40f), UiModels.dp(activity, 380f));
            lp.height = ViewGroup.LayoutParams.WRAP_CONTENT;
            window.setAttributes(lp);
        }
        return new DialogShell(dialog, card);
    }

    private static EditText makeOinkInput(Context context,
                                          StudioDrawables.Palette palette,
                                          String hint,
                                          String initialValue,
                                          int inputType,
                                          int imeOptions) {
        return makeOinkInput(context, palette, hint, initialValue, inputType, imeOptions, 46f, false);
    }

    private static EditText makeOinkInput(Context context,
                                          StudioDrawables.Palette palette,
                                          String hint,
                                          String initialValue,
                                          int inputType,
                                          int imeOptions,
                                          float heightDp,
                                          boolean borderlessRest) {
        final EditText edit = new EditText(context);
        edit.setHint(hint);
        edit.setHintTextColor(palette.inkMuted);
        edit.setTextColor(palette.ink);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
        edit.setSingleLine(true);
        edit.setInputType(inputType);
        edit.setImeOptions(imeOptions | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        final int padH = UiModels.dp(context, 12f);
        edit.setPadding(padH, 0, padH, 0);
        edit.setGravity(Gravity.CENTER_VERTICAL);
        final float restStroke = borderlessRest ? 0f : 1.0f;
        final int restStrokeColor = borderlessRest ? Color.TRANSPARENT : palette.hairline;
        final float focusStroke = borderlessRest ? 1.0f : 1.5f;
        final int focusStrokeColor = borderlessRest ? palette.hairline : palette.accent;
        edit.setBackground(StudioDrawables.card(
            context, palette.subtle, restStrokeColor, 12f, restStroke));
        edit.setOnFocusChangeListener((v, hasFocus) -> edit.setBackground(StudioDrawables.card(
            context,
            palette.subtle,
            hasFocus ? focusStrokeColor : restStrokeColor,
            12f,
            hasFocus ? focusStroke : restStroke)));
        if (initialValue != null && !initialValue.isEmpty()) {
            edit.setText(initialValue);
            edit.setSelection(initialValue.length());
        }
        final int minHeightPx = UiModels.dp(context, heightDp);
        edit.setMinHeight(minHeightPx);
        edit.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, minHeightPx));
        return edit;
    }

    private static TextView makeFieldLabel(Context context,
                                           StudioDrawables.Palette palette,
                                           String label) {
        final TextView tv = new TextView(context);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(palette.inkSecondary);
        return tv;
    }

    private static TextView makeDialogButton(Context context,
                                             StudioDrawables.Palette palette,
                                             String label,
                                             int fillColor,
                                             int textColor,
                                             boolean bold,
                                             Runnable onTap) {
        final TextView btn = new TextView(context);
        btn.setText(label);
        btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        btn.setTypeface(bold ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
        btn.setTextColor(textColor);
        btn.setGravity(Gravity.CENTER);
        btn.setSingleLine(true);
        btn.setBackground(StudioDrawables.card(
            context, fillColor, Color.TRANSPARENT, 13f, 0f));
        btn.setLayoutParams(new LinearLayout.LayoutParams(
            0, UiModels.dp(context, 44f), 1f));
        UiModels.attachPressScale(btn);
        btn.setOnClickListener(v -> onTap.run());
        return btn;
    }

    private static LinearLayout makeButtonRow(Context context,
                                              StudioDrawables.Palette palette,
                                              String cancelLabel,
                                              Runnable onCancel,
                                              String confirmLabel,
                                              boolean danger,
                                              Runnable onConfirm) {
        final LinearLayout row = new LinearLayout(context);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);

        final TextView cancelBtn = makeDialogButton(
            context, palette, cancelLabel, palette.subtle, palette.ink, false, onCancel);
        final LinearLayout.LayoutParams cLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(context, 44f), 1f);
        cLp.rightMargin = UiModels.dp(context, 10f);
        row.addView(cancelBtn, cLp);

        final int primaryBg = danger ? palette.danger : palette.accent;
        final int primaryFg = danger ? Color.WHITE : palette.accentFg;
        final TextView confirmBtn = makeDialogButton(
            context, palette, confirmLabel, primaryBg, primaryFg, true, onConfirm);
        row.addView(confirmBtn, new LinearLayout.LayoutParams(
            0, UiModels.dp(context, 44f), 1f));
        return row;
    }

    private static void showSoftKeyboardFor(Context context, EditText edit) {
        edit.requestFocus();
        edit.setSelection(edit.getText().length());
        edit.post(() -> {
            final InputMethodManager imm =
                (InputMethodManager) context.getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) {
                imm.showSoftInput(edit, InputMethodManager.SHOW_IMPLICIT);
            }
        });
    }

    static void showConfirmDialog(Activity activity,
                                  StudioDrawables.Palette palette,
                                  String title,
                                  String message,
                                  String confirmLabel,
                                  boolean danger,
                                  Runnable onConfirm) {
        final DialogShell shell = createDialogShell(activity, palette, title, message);
        shell.card.addView(makeButtonRow(
            activity, palette,
            "取消", shell.dialog::dismiss,
            confirmLabel, danger,
            () -> {
                shell.dialog.dismiss();
                if (onConfirm != null) {
                    onConfirm.run();
                }
            }));
        shell.dialog.show();
    }

    static void showOptionsDialog(Activity activity,
                                  StudioDrawables.Palette palette,
                                  String title,
                                  String subtitle,
                                  List<OptionItem> items) {
        final Dialog dialog = new Dialog(activity);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setCanceledOnTouchOutside(true);

        final LinearLayout sheet = new LinearLayout(activity);
        sheet.setOrientation(LinearLayout.VERTICAL);
        sheet.setPadding(
            UiModels.dp(activity, 18f), UiModels.dp(activity, 18f),
            UiModels.dp(activity, 18f), UiModels.dp(activity, 20f));
        sheet.setBackground(StudioDrawables.bottomSheet(
            activity, palette.cardSolid, palette.hairline, 22f, 0.8f));

        if (!TextUtils.isEmpty(title)) {
            final TextView titleTv = new TextView(activity);
            titleTv.setText(title);
            titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f);
            titleTv.setTypeface(Typeface.DEFAULT_BOLD);
            titleTv.setTextColor(palette.ink);
            sheet.addView(titleTv, UiModels.bottomMarginLp(
                activity, TextUtils.isEmpty(subtitle) ? 12f : 3f));
        }
        if (!TextUtils.isEmpty(subtitle)) {
            final TextView subTv = new TextView(activity);
            subTv.setText(subtitle);
            subTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            subTv.setTextColor(palette.inkSecondary);
            sheet.addView(subTv, UiModels.bottomMarginLp(activity, 12f));
        }

        for (int i = 0; i < items.size(); i++) {
            final OptionItem item = items.get(i);
            final TextView btn = new TextView(activity);
            btn.setText(item.label);
            btn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f);
            btn.setTypeface(Typeface.DEFAULT_BOLD);
            btn.setTextColor(item.danger ? palette.danger : palette.ink);
            btn.setGravity(Gravity.CENTER);
            btn.setSingleLine(true);
            btn.setBackground(StudioDrawables.card(
                activity, palette.surface, palette.hairline, 12f, 0.8f));
            UiModels.attachPressScale(btn);
            btn.setOnClickListener(v -> {
                dialog.dismiss();
                if (item.onTap != null) {
                    item.onTap.run();
                }
            });
            final LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 44f));
            lp.bottomMargin = UiModels.dp(activity, 8f);
            sheet.addView(btn, lp);
        }

        final TextView cancelBtn = makeDialogButton(
            activity, palette, "取消", palette.subtle, palette.inkSecondary, false, dialog::dismiss);
        final LinearLayout.LayoutParams cancelLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 44f));
        cancelLp.topMargin = UiModels.dp(activity, 2f);
        sheet.addView(cancelBtn, cancelLp);

        dialog.setContentView(sheet);
        final Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            final WindowManager.LayoutParams lp = window.getAttributes();
            lp.dimAmount = 0.40f;
            lp.gravity = Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL;
            final int screenW = activity.getResources().getDisplayMetrics().widthPixels;
            final boolean wide = DeviceLayout.windowWidthDp(activity) >= 600f;
            lp.width = wide ? Math.min(screenW, UiModels.dp(activity, 460f)) : ViewGroup.LayoutParams.MATCH_PARENT;
            lp.height = ViewGroup.LayoutParams.WRAP_CONTENT;
            window.setAttributes(lp);
        }
        dialog.show();
    }

    static void showLanPinDialog(Activity activity,
                                 StudioDrawables.Palette palette,
                                 String hostName,
                                 String ip,
                                 int port,
                                 StringCallback onSubmit) {
        final String subtitle = "请输入 " + hostName + "（" + ip + ":" + port + "）屏幕上的 6 位数字配对码";
        final DialogShell shell = createDialogShell(activity, palette, "局域网配对", subtitle);

        final PinCodeInputView pinView = new PinCodeInputView(activity, palette);
        shell.card.addView(pinView, UiModels.bottomMarginLp(activity, 18f));

        final Runnable submitAction = () -> {
            final String pin = pinView.getCode();
            if (pin.length() != 6) {
                Toast.makeText(activity, "请输入完整的 6 位数字配对码", Toast.LENGTH_SHORT).show();
                return;
            }
            shell.dialog.dismiss();
            if (onSubmit != null) {
                onSubmit.onSubmit(pin);
            }
        };
        pinView.setOnDoneListener(submitAction);

        shell.card.addView(makeButtonRow(
            activity, palette,
            "取消", shell.dialog::dismiss,
            "配对并连接", false, submitAction));
        shell.dialog.show();
        pinView.focusAndShowKeyboard(activity);
    }

    static void showLanQrUriDialog(Activity activity,
                                   StudioDrawables.Palette palette,
                                   StringCallback onSubmit) {
        final DialogShell shell = createDialogShell(
            activity, palette,
            "粘贴配对链接",
            "粘贴电脑端复制的 deskmate://pair?... 链接，自动完成局域网配对");

        final EditText input = makeOinkInput(
            activity, palette,
            "deskmate://pair?v=2&ip=...&port=19820&fp=...&tok=...", "",
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI,
            EditorInfo.IME_ACTION_DONE);
        final LinearLayout.LayoutParams inputLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 46f));
        inputLp.bottomMargin = UiModels.dp(activity, 12f);
        shell.card.addView(input, inputLp);

        // Quick clipboard paste pill button
        final LinearLayout pasteRow = new LinearLayout(activity);
        pasteRow.setOrientation(LinearLayout.HORIZONTAL);
        pasteRow.setGravity(Gravity.START);

        final TextView pastePill = new TextView(activity);
        pastePill.setText("从剪贴板粘贴");
        pastePill.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        pastePill.setTypeface(Typeface.DEFAULT_BOLD);
        pastePill.setTextColor(palette.accentDeep);
        pastePill.setGravity(Gravity.CENTER);
        pastePill.setPadding(
            UiModels.dp(activity, 14f), UiModels.dp(activity, 7f),
            UiModels.dp(activity, 14f), UiModels.dp(activity, 7f));
        pastePill.setBackground(StudioDrawables.pill(
            activity, palette.accentSoft, palette.accentBorder, 0.8f));
        UiModels.attachPressScale(pastePill);
        pastePill.setOnClickListener(v -> {
            final ClipboardManager cm =
                (ClipboardManager) activity.getSystemService(Context.CLIPBOARD_SERVICE);
            CharSequence clipText = null;
            if (cm != null && cm.hasPrimaryClip()) {
                final ClipData clip = cm.getPrimaryClip();
                if (clip != null && clip.getItemCount() > 0) {
                    clipText = clip.getItemAt(0).coerceToText(activity);
                }
            }
            if (clipText != null && clipText.toString().trim().length() > 0) {
                final String pasted = clipText.toString().trim();
                input.setText(pasted);
                input.setSelection(pasted.length());
            } else {
                Toast.makeText(activity, "剪贴板为空", Toast.LENGTH_SHORT).show();
            }
        });
        pasteRow.addView(pastePill);
        shell.card.addView(pasteRow, UiModels.bottomMarginLp(activity, 18f));

        final Runnable submitAction = () -> {
            final String text = input.getText() != null ? input.getText().toString().trim() : "";
            if (text.isEmpty()) {
                Toast.makeText(activity, "请粘贴有效的配对链接", Toast.LENGTH_SHORT).show();
                return;
            }
            shell.dialog.dismiss();
            if (onSubmit != null) {
                onSubmit.onSubmit(text);
            }
        };
        input.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                submitAction.run();
                return true;
            }
            return false;
        });

        shell.card.addView(makeButtonRow(
            activity, palette,
            "取消", shell.dialog::dismiss,
            "解析并连接", false, submitAction));
        shell.dialog.show();
        showSoftKeyboardFor(activity, input);
    }

    static void showLanManualDialog(Activity activity,
                                    StudioDrawables.Palette palette,
                                    String prefillIp,
                                    int prefillPort,
                                    String prefillTitle,
                                    ManualConnectCallback onSubmit,
                                    Runnable onScanQr) {
        showLanManualDialog(activity, palette, prefillIp, prefillPort, prefillTitle,
            onSubmit, onScanQr, null, null);
    }

    static void showLanManualDialog(Activity activity,
                                    StudioDrawables.Palette palette,
                                    String prefillIp,
                                    int prefillPort,
                                    String prefillTitle,
                                    ManualConnectCallback onSubmit,
                                    Runnable onScanQr,
                                    ProbeHostCallback onProbe) {
        showLanManualDialog(activity, palette, prefillIp, prefillPort, prefillTitle,
            onSubmit, onScanQr, onProbe, null);
    }

    static void showLanManualDialog(Activity activity,
                                    StudioDrawables.Palette palette,
                                    String prefillIp,
                                    int prefillPort,
                                    String prefillTitle,
                                    ManualConnectCallback onSubmit,
                                    Runnable onScanQr,
                                    ProbeHostCallback onProbe,
                                    LanClientPolicy.ManualLanProbeState externalProbeState) {
        final LanClientPolicy.ManualLanProbeState probeState =
            externalProbeState != null ? externalProbeState : new LanClientPolicy.ManualLanProbeState();
        probeState.onDialogOpened(prefillIp, prefillPort, prefillTitle);
        final Dialog dialog = new Dialog(activity);
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE);
        dialog.setCanceledOnTouchOutside(true);
        dialog.setOnDismissListener(d -> probeState.onDialogClosed());

        final LinearLayout sheet = new LinearLayout(activity);
        sheet.setOrientation(LinearLayout.VERTICAL);
        sheet.setPadding(
            UiModels.dp(activity, 20f), UiModels.dp(activity, 18f),
            UiModels.dp(activity, 20f), UiModels.dp(activity, 22f));
        sheet.setBackground(StudioDrawables.bottomSheet(
            activity, palette.cardSolid, palette.hairline, 24f, 0.8f));

        // Title row: bold title on left, 32dp circle X close button on right
        final LinearLayout header = new LinearLayout(activity);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);

        final TextView titleTv = new TextView(activity);
        titleTv.setText(!TextUtils.isEmpty(prefillTitle) ? ("配对 " + prefillTitle) : "添加局域网电脑");
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 17f);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titleTv.setTextColor(palette.ink);
        header.addView(titleTv, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final FrameLayout closeBtn = new FrameLayout(activity);
        closeBtn.setClickable(true);
        closeBtn.setFocusable(true);
        closeBtn.setContentDescription("关闭");
        closeBtn.setBackground(StudioDrawables.circleButton(
            activity, palette.subtle, Color.TRANSPARENT, 0f));
        final ImageView closeIcon = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.CLOSE, palette.inkSecondary, 16f);
        final int cPx = UiModels.dp(activity, 16f);
        closeBtn.addView(closeIcon, new FrameLayout.LayoutParams(cPx, cPx, Gravity.CENTER));
        UiModels.attachPressScale(closeBtn);
        closeBtn.setOnClickListener(v -> dialog.dismiss());
        header.addView(closeBtn, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 32f), UiModels.dp(activity, 32f)));
        sheet.addView(header, UiModels.bottomMarginLp(activity, 14f));

        // Field 1: 局域网私网或 Tailscale IP + port side-by-side
        final TextView ipLbl = new TextView(activity);
        ipLbl.setText("私有局域网或 Tailscale IP");
        ipLbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        ipLbl.setTextColor(palette.inkSecondary);
        sheet.addView(ipLbl, UiModels.bottomMarginLp(activity, 8f));

        final LinearLayout addrRow = new LinearLayout(activity);
        addrRow.setOrientation(LinearLayout.HORIZONTAL);
        addrRow.setGravity(Gravity.CENTER_VERTICAL);

        final EditText ipEdit = makeOinkInput(
            activity, palette,
            "例如 192.168.1.10 或 100.x.y.z", prefillIp != null ? prefillIp : "",
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI,
            EditorInfo.IME_ACTION_NEXT, 44f, true);
        final LinearLayout.LayoutParams ipLp = new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 44f), 1f);
        ipLp.rightMargin = UiModels.dp(activity, 8f);
        addrRow.addView(ipEdit, ipLp);

        final String initialPort = prefillPort > 0 ? String.valueOf(prefillPort) : "19820";
        final EditText portEdit = makeOinkInput(
            activity, palette,
            "端口", initialPort,
            InputType.TYPE_CLASS_NUMBER,
            EditorInfo.IME_ACTION_NEXT, 44f, true);
        portEdit.setFontFeatureSettings("tnum");
        portEdit.setFilters(new InputFilter[] { new InputFilter.LengthFilter(5) });
        addrRow.addView(portEdit, new LinearLayout.LayoutParams(
            UiModels.dp(activity, 96f), UiModels.dp(activity, 44f)));
        sheet.addView(addrRow, UiModels.bottomMarginLp(activity, onProbe != null ? 8f : 14f));

        final TextView[] probeBtnRef = new TextView[1];
        final TextView[] probeStatusRef = new TextView[1];
        ipEdit.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {}

            @Override
            public void afterTextChanged(Editable s) {
                final String nextText = s != null ? s.toString() : "";
                if (probeState.onIpChanged(nextText)) {
                    titleTv.setText("添加局域网电脑");
                    portEdit.setText(String.valueOf(LanClientPolicy.DEFAULT_TCP_PORT));
                    if (probeBtnRef[0] != null) {
                        probeBtnRef[0].setEnabled(true);
                        probeBtnRef[0].setText("探测");
                    }
                    if (probeStatusRef[0] != null) {
                        probeStatusRef[0].setText("");
                    }
                }
            }
        });

        if (onProbe != null) {
            final LinearLayout probeRow = new LinearLayout(activity);
            probeRow.setOrientation(LinearLayout.HORIZONTAL);
            probeRow.setGravity(Gravity.CENTER_VERTICAL);

            final TextView probeBtn = new TextView(activity);
            probeBtn.setText("探测");
            probeBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
            probeBtn.setTypeface(Typeface.DEFAULT_BOLD);
            probeBtn.setTextColor(palette.accentDeep);
            probeBtn.setGravity(Gravity.CENTER);
            probeBtn.setSingleLine(true);
            probeBtn.setPadding(
                UiModels.dp(activity, 12f), 0,
                UiModels.dp(activity, 12f), 0);
            probeBtn.setBackground(StudioDrawables.card(
                activity, palette.accentSoft, palette.accentBorder, 8f, 0.8f));
            UiModels.attachPressScale(probeBtn);
            final LinearLayout.LayoutParams probeBtnLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 30f));
            probeBtnLp.rightMargin = UiModels.dp(activity, 8f);
            probeRow.addView(probeBtn, probeBtnLp);
            probeBtnRef[0] = probeBtn;

            final TextView probeStatusTv = new TextView(activity);
            probeStatusTv.setText("");
            probeStatusTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
            probeStatusTv.setTextColor(palette.inkSecondary);
            probeStatusTv.setMaxLines(2);
            probeRow.addView(probeStatusTv, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            probeStatusRef[0] = probeStatusTv;

            final ProbeGate gate = new ProbeGate() {
                @Override
                public boolean isDialogShowing() {
                    return dialog.isShowing();
                }

                @Override
                public String getCurrentIp() {
                    return ipEdit.getText() != null ? ipEdit.getText().toString().trim() : "";
                }
            };

            probeBtn.setOnClickListener(v -> {
                if (probeState.isProbing()) {
                    return;
                }
                final String targetIp = gate.getCurrentIp();
                if (targetIp.isEmpty()) {
                    probeStatusTv.setTextColor(palette.inkSecondary);
                    probeStatusTv.setText("请先输入私有局域网或 Tailscale IP");
                    return;
                }
                final long token = probeState.beginProbe(targetIp);
                if (token <= 0L) {
                    return;
                }
                probeBtn.setEnabled(false);
                probeBtn.setText("探测中…");
                probeStatusTv.setTextColor(palette.inkSecondary);
                probeStatusTv.setText("正在向 " + targetIp + " 发送单播探测 (UDP 19822)…");
                onProbe.onProbe(token, targetIp, gate, host -> {
                    if (!dialog.isShowing()) {
                        return;
                    }
                    final String currentIp = gate.getCurrentIp();
                    if (!probeState.canApplyProbeResult(token, currentIp) && probeState.isProbing()) {
                        return;
                    }
                    probeBtn.setEnabled(true);
                    probeBtn.setText("探测");
                    if (host != null && targetIp.equals(currentIp)) {
                        portEdit.setText(String.valueOf(host.port));
                        titleTv.setText("配对 " + host.hostName);
                        probeStatusTv.setTextColor(palette.positive);
                        final String linkTag = host.isUsbIp ? "USB 共享网络 · " : "";
                        probeStatusTv.setText("已探测到 " + host.hostName + "（" + linkTag + host.ip + ":" + host.port
                            + " · " + (host.trusted ? "已配对" : "待配对") + "）");
                    } else if (targetIp.equals(currentIp)) {
                        probeStatusTv.setTextColor(palette.inkSecondary);
                        probeStatusTv.setText("未收到该 IP 的探测响应，仍可直接尝试连接");
                    }
                });
            });
            sheet.addView(probeRow, UiModels.bottomMarginLp(activity, 12f));
        }

        // Field 2: 6 位配对码（已信任电脑可留空）
        final TextView pinLbl = new TextView(activity);
        pinLbl.setText("6 位配对码（已信任电脑可留空）");
        pinLbl.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f);
        pinLbl.setTextColor(palette.inkSecondary);
        sheet.addView(pinLbl, UiModels.bottomMarginLp(activity, 8f));

        final EditText pinEdit = makeOinkInput(
            activity, palette,
            "输入电脑端显示的 6 位数字码", "",
            InputType.TYPE_CLASS_NUMBER,
            EditorInfo.IME_ACTION_DONE, 44f, true);
        pinEdit.setFontFeatureSettings("tnum");
        pinEdit.setFilters(new InputFilter[] { new InputFilter.LengthFilter(6) });
        final LinearLayout.LayoutParams pinLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 44f));
        pinLp.bottomMargin = UiModels.dp(activity, 18f);
        sheet.addView(pinEdit, pinLp);

        // Bottom actions: [Scan Icon + 扫码配对] + [flex=1 连接并配对]
        final LinearLayout actionRow = new LinearLayout(activity);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);
        actionRow.setGravity(Gravity.CENTER_VERTICAL);

        final LinearLayout scanBtn = new LinearLayout(activity);
        scanBtn.setOrientation(LinearLayout.HORIZONTAL);
        scanBtn.setGravity(Gravity.CENTER);
        scanBtn.setClickable(true);
        scanBtn.setFocusable(true);
        scanBtn.setPadding(
            UiModels.dp(activity, 16f), 0,
            UiModels.dp(activity, 16f), 0);
        scanBtn.setBackground(StudioDrawables.card(
            activity, palette.subtle, Color.TRANSPARENT, 12f, 0f));

        final ImageView scanIcon = UiIcons.glyphImage(
            activity, VectorGlyphDrawable.Glyph.SCAN_QR, palette.ink, 16f);
        final int sPx = UiModels.dp(activity, 16f);
        final LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(sPx, sPx);
        sLp.rightMargin = UiModels.dp(activity, 6f);
        scanBtn.addView(scanIcon, sLp);

        final TextView scanTv = new TextView(activity);
        scanTv.setText("扫码配对");
        scanTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        scanTv.setTypeface(Typeface.DEFAULT_BOLD);
        scanTv.setTextColor(palette.ink);
        scanBtn.addView(scanTv);
        UiModels.attachPressScale(scanBtn);
        scanBtn.setOnClickListener(v -> {
            dialog.dismiss();
            if (onScanQr != null) {
                onScanQr.run();
            }
        });
        final LinearLayout.LayoutParams scanBtnLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.WRAP_CONTENT, UiModels.dp(activity, 44f));
        scanBtnLp.rightMargin = UiModels.dp(activity, 10f);
        actionRow.addView(scanBtn, scanBtnLp);

        final Runnable submitAction = () -> {
            final String ip = ipEdit.getText() != null ? ipEdit.getText().toString().trim() : "";
            final String portStr = portEdit.getText() != null ? portEdit.getText().toString().trim() : "";
            final String pin = pinEdit.getText() != null ? pinEdit.getText().toString().trim() : "";
            if (ip.isEmpty()) {
                Toast.makeText(activity, "请输入局域网私网 IP", Toast.LENGTH_SHORT).show();
                return;
            }
            int port = LanClientPolicy.DEFAULT_TCP_PORT;
            if (!portStr.isEmpty()) {
                try {
                    final int parsedPort = Integer.parseInt(portStr);
                    if (parsedPort <= 0 || parsedPort > 65535) {
                        Toast.makeText(activity, "端口须在 1–65535 之间", Toast.LENGTH_SHORT).show();
                        return;
                    }
                    port = parsedPort;
                } catch (NumberFormatException ignored) {
                    Toast.makeText(activity, "端口格式无效", Toast.LENGTH_SHORT).show();
                    return;
                }
            }
            if (!pin.isEmpty() && !LanClientPolicy.isValidPin(pin)) {
                Toast.makeText(activity, "配对码需为 6 位数字或留空", Toast.LENGTH_SHORT).show();
                return;
            }
            if (onSubmit != null) {
                onSubmit.onSubmit(ip, port, pin);
            }
            dialog.dismiss();
        };

        final TextView connectBtn = makeDialogButton(
            activity, palette, "连接并配对", palette.accent, palette.accentFg, true, submitAction);
        connectBtn.setBackground(StudioDrawables.card(
            activity, palette.accent, Color.TRANSPARENT, 12f, 0f));
        actionRow.addView(connectBtn, new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 44f), 1f));
        sheet.addView(actionRow);

        ipEdit.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_NEXT) {
                pinEdit.requestFocus();
                return true;
            }
            return false;
        });
        pinEdit.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                submitAction.run();
                return true;
            }
            return false;
        });

        dialog.setContentView(sheet);
        final Window window = dialog.getWindow();
        if (window != null) {
            window.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
            final WindowManager.LayoutParams lp = window.getAttributes();
            lp.dimAmount = 0.40f;
            lp.gravity = Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL;
            final int screenW = activity.getResources().getDisplayMetrics().widthPixels;
            final boolean wide = DeviceLayout.windowWidthDp(activity) >= 600f;
            lp.width = wide ? Math.min(screenW, UiModels.dp(activity, 460f)) : ViewGroup.LayoutParams.MATCH_PARENT;
            lp.height = ViewGroup.LayoutParams.WRAP_CONTENT;
            window.setAttributes(lp);
        }
        dialog.show();
        if (TextUtils.isEmpty(prefillIp)) {
            showSoftKeyboardFor(activity, ipEdit);
        } else {
            showSoftKeyboardFor(activity, pinEdit);
        }
    }

    static void showCustomResolutionDialog(Activity activity,
                                           StudioDrawables.Palette palette,
                                           int currentWidth,
                                           int currentHeight,
                                           ResolutionCallback onSubmit) {
        final DialogShell shell = createDialogShell(
            activity, palette,
            "自定义分辨率",
            "范围：宽 640–3840 · 高 480–2160（自动对齐偶数像素）");

        final LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);

        final LinearLayout leftCol = new LinearLayout(activity);
        leftCol.setOrientation(LinearLayout.VERTICAL);
        leftCol.addView(makeFieldLabel(activity, palette, "宽度（px）"),
            UiModels.bottomMarginLp(activity, 6f));
        final EditText wEdit = makeOinkInput(
            activity, palette, "例如 2560", String.valueOf(currentWidth),
            InputType.TYPE_CLASS_NUMBER, EditorInfo.IME_ACTION_NEXT);
        wEdit.setFontFeatureSettings("tnum");
        leftCol.addView(wEdit);
        row.addView(leftCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        final TextView cross = new TextView(activity);
        cross.setText("×");
        cross.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f);
        cross.setTypeface(Typeface.DEFAULT_BOLD);
        cross.setTextColor(palette.inkMuted);
        cross.setGravity(Gravity.CENTER);
        final LinearLayout.LayoutParams crossLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 28f), ViewGroup.LayoutParams.WRAP_CONTENT);
        crossLp.topMargin = UiModels.dp(activity, 20f);
        row.addView(cross, crossLp);

        final LinearLayout rightCol = new LinearLayout(activity);
        rightCol.setOrientation(LinearLayout.VERTICAL);
        rightCol.addView(makeFieldLabel(activity, palette, "高度（px）"),
            UiModels.bottomMarginLp(activity, 6f));
        final EditText hEdit = makeOinkInput(
            activity, palette, "例如 1440", String.valueOf(currentHeight),
            InputType.TYPE_CLASS_NUMBER, EditorInfo.IME_ACTION_DONE);
        hEdit.setFontFeatureSettings("tnum");
        rightCol.addView(hEdit);
        row.addView(rightCol, new LinearLayout.LayoutParams(
            0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        shell.card.addView(row, UiModels.bottomMarginLp(activity, 18f));

        final Runnable submitAction = () -> {
            try {
                final int w = UiModels.clampCustomWidth(Integer.parseInt(wEdit.getText().toString().trim()));
                final int h = UiModels.clampCustomHeight(Integer.parseInt(hEdit.getText().toString().trim()));
                shell.dialog.dismiss();
                if (onSubmit != null) {
                    onSubmit.onSubmit(w, h);
                }
            } catch (NumberFormatException ignored) {
                Toast.makeText(activity, "请输入有效的数字分辨率", Toast.LENGTH_SHORT).show();
            }
        };
        hEdit.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                submitAction.run();
                return true;
            }
            return false;
        });

        shell.card.addView(makeButtonRow(
            activity, palette,
            "取消", shell.dialog::dismiss,
            "应用", false, submitAction));
        shell.dialog.show();
        showSoftKeyboardFor(activity, wEdit);
    }

    static void showCustomAccentDialog(Activity activity,
                                       StudioDrawables.Palette palette,
                                       String currentHex,
                                       StringCallback onSubmit) {
        final DialogShell shell = createDialogShell(
            activity, palette,
            "自定义主题色",
            "输入 6 位十六进制色值，实时预览主题色圆点");

        final LinearLayout inputRow = new LinearLayout(activity);
        inputRow.setOrientation(LinearLayout.HORIZONTAL);
        inputRow.setGravity(Gravity.CENTER_VERTICAL);

        final View swatchDot = new View(activity);
        final int initialColor = ThemeTokens.parseHexRgb(currentHex);
        swatchDot.setBackground(StudioDrawables.circleButton(
            activity,
            initialColor != 0 ? initialColor : palette.accent,
            palette.hairline, 1.2f));
        final LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(
            UiModels.dp(activity, 34f), UiModels.dp(activity, 34f));
        dotLp.rightMargin = UiModels.dp(activity, 12f);
        inputRow.addView(swatchDot, dotLp);

        final EditText hexEdit = makeOinkInput(
            activity, palette, ThemeTokens.formatHexRgb(palette.accent), currentHex,
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS,
            EditorInfo.IME_ACTION_DONE);
        hexEdit.setTypeface(Typeface.MONOSPACE);
        hexEdit.setFilters(new InputFilter[] { new InputFilter.LengthFilter(7) });
        hexEdit.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}

            @Override
            public void onTextChanged(CharSequence s, int start, int before, int count) {}

            @Override
            public void afterTextChanged(Editable s) {
                final int parsed = ThemeTokens.parseHexRgb(s != null ? s.toString() : "");
                if (parsed != 0) {
                    swatchDot.setBackground(StudioDrawables.circleButton(
                        activity, parsed, palette.hairline, 1.2f));
                } else {
                    swatchDot.setBackground(StudioDrawables.circleButton(
                        activity, palette.subtle, palette.hairline, 1.2f));
                }
            }
        });
        inputRow.addView(hexEdit, new LinearLayout.LayoutParams(
            0, UiModels.dp(activity, 46f), 1f));

        shell.card.addView(inputRow, UiModels.bottomMarginLp(activity, 18f));

        final Runnable submitAction = () -> {
            final int parsed = ThemeTokens.parseHexRgb(
                hexEdit.getText() != null ? hexEdit.getText().toString() : "");
            if (parsed == 0) {
                Toast.makeText(activity, "请输入有效的 6 位十六进制颜色，例如 " + ThemeTokens.formatHexRgb(palette.accent),
                    Toast.LENGTH_SHORT).show();
                return;
            }
            shell.dialog.dismiss();
            if (onSubmit != null) {
                onSubmit.onSubmit(ThemeTokens.formatHexRgb(parsed));
            }
        };
        hexEdit.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                submitAction.run();
                return true;
            }
            return false;
        });

        shell.card.addView(makeButtonRow(
            activity, palette,
            "取消", shell.dialog::dismiss,
            "应用", false, submitAction));
        shell.dialog.show();
        showSoftKeyboardFor(activity, hexEdit);
    }
}
