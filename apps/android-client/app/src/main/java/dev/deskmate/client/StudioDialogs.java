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
        void onSubmit(String addressText, String pin);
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
        final EditText edit = new EditText(context);
        edit.setHint(hint);
        edit.setHintTextColor(palette.inkMuted);
        edit.setTextColor(palette.ink);
        edit.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
        edit.setSingleLine(true);
        edit.setInputType(inputType);
        edit.setImeOptions(imeOptions | EditorInfo.IME_FLAG_NO_EXTRACT_UI);
        final int padH = UiModels.dp(context, 14f);
        edit.setPadding(padH, 0, padH, 0);
        edit.setGravity(Gravity.CENTER_VERTICAL);
        edit.setBackground(StudioDrawables.card(
            context, palette.subtle, palette.hairline, 12f, 1.0f));
        edit.setOnFocusChangeListener((v, hasFocus) -> edit.setBackground(StudioDrawables.card(
            context,
            palette.subtle,
            hasFocus ? palette.accent : palette.hairline,
            12f,
            hasFocus ? 1.5f : 1.0f)));
        if (initialValue != null && !initialValue.isEmpty()) {
            edit.setText(initialValue);
            edit.setSelection(initialValue.length());
        }
        edit.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(context, 46f)));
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
        final DialogShell shell = createDialogShell(activity, palette, title, subtitle);

        final LinearLayout listWrap = new LinearLayout(activity);
        listWrap.setOrientation(LinearLayout.VERTICAL);
        listWrap.setBackground(StudioDrawables.card(
            activity, palette.subtle, palette.hairline, 14f, 0.8f));
        for (int i = 0; i < items.size(); i++) {
            final OptionItem item = items.get(i);
            final LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.HORIZONTAL);
            row.setGravity(Gravity.CENTER_VERTICAL);
            row.setClickable(true);
            row.setFocusable(true);
            row.setPadding(
                UiModels.dp(activity, 14f), UiModels.dp(activity, 13f),
                UiModels.dp(activity, 14f), UiModels.dp(activity, 13f));

            final TextView tv = new TextView(activity);
            tv.setText(item.label);
            tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14.5f);
            tv.setTypeface(item.danger ? Typeface.DEFAULT_BOLD : Typeface.DEFAULT);
            tv.setTextColor(item.danger ? palette.danger : palette.ink);
            row.addView(tv, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

            final ImageView chev = UiIcons.glyphImage(
                activity, VectorGlyphDrawable.Glyph.CHEVRON_RIGHT,
                item.danger ? palette.danger : palette.inkMuted, 16f);
            row.addView(chev, new LinearLayout.LayoutParams(
                UiModels.dp(activity, 16f), UiModels.dp(activity, 16f)));

            UiModels.attachPressScale(row);
            row.setOnClickListener(v -> {
                shell.dialog.dismiss();
                if (item.onTap != null) {
                    item.onTap.run();
                }
            });
            listWrap.addView(row);

            if (i + 1 < items.size()) {
                final View div = UiModels.makeHairlineDivider(activity, palette.softHairline, 0.7f);
                final LinearLayout.LayoutParams dLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, Math.max(1, UiModels.dp(activity, 0.7f)));
                dLp.leftMargin = UiModels.dp(activity, 14f);
                dLp.rightMargin = UiModels.dp(activity, 14f);
                listWrap.addView(div, dLp);
            }
        }
        shell.card.addView(listWrap, UiModels.bottomMarginLp(activity, 14f));

        final TextView cancelBtn = makeDialogButton(
            activity, palette, "取消", palette.subtle, palette.ink, false, shell.dialog::dismiss);
        cancelBtn.setLayoutParams(new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 44f)));
        shell.card.addView(cancelBtn);
        shell.dialog.show();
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
            "deskmate://pair?ip=...&port=...&pin=...", "",
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI,
            EditorInfo.IME_ACTION_DONE);
        shell.card.addView(input, UiModels.bottomMarginLp(activity, 12f));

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
                                    ManualConnectCallback onSubmit,
                                    Runnable onSwitchToQrUri) {
        final DialogShell shell = createDialogShell(
            activity, palette,
            "添加局域网电脑",
            "输入电脑局域网地址及 6 位数字配对码（已信任主机可留空配对码）");

        shell.card.addView(makeFieldLabel(activity, palette, "电脑地址"),
            UiModels.bottomMarginLp(activity, 6f));
        final EditText addrEdit = makeOinkInput(
            activity, palette,
            "192.168.x.x 或 192.168.x.x:47989", "",
            InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI,
            EditorInfo.IME_ACTION_NEXT);
        shell.card.addView(addrEdit, UiModels.bottomMarginLp(activity, 14f));

        shell.card.addView(makeFieldLabel(activity, palette, "6 位数字配对码（首次配对必填）"),
            UiModels.bottomMarginLp(activity, 6f));
        final PinCodeInputView pinView = new PinCodeInputView(activity, palette);
        shell.card.addView(pinView, UiModels.bottomMarginLp(activity, 12f));

        if (onSwitchToQrUri != null) {
            final LinearLayout linkRow = new LinearLayout(activity);
            linkRow.setOrientation(LinearLayout.HORIZONTAL);
            linkRow.setGravity(Gravity.START);

            final TextView qrBtn = new TextView(activity);
            qrBtn.setText("改用粘贴配对链接 →");
            qrBtn.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            qrBtn.setTypeface(Typeface.DEFAULT_BOLD);
            qrBtn.setTextColor(palette.accentDeep);
            qrBtn.setPadding(
                UiModels.dp(activity, 12f), UiModels.dp(activity, 6f),
                UiModels.dp(activity, 12f), UiModels.dp(activity, 6f));
            qrBtn.setBackground(StudioDrawables.pill(
                activity, palette.accentSoft, Color.TRANSPARENT, 0f));
            UiModels.attachPressScale(qrBtn);
            qrBtn.setOnClickListener(v -> {
                shell.dialog.dismiss();
                onSwitchToQrUri.run();
            });
            linkRow.addView(qrBtn);
            shell.card.addView(linkRow, UiModels.bottomMarginLp(activity, 16f));
        } else {
            final View spacer = new View(activity);
            shell.card.addView(spacer, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, UiModels.dp(activity, 6f)));
        }

        final Runnable submitAction = () -> {
            final String addr = addrEdit.getText() != null ? addrEdit.getText().toString().trim() : "";
            final String pin = pinView.getCode();
            if (addr.isEmpty()) {
                Toast.makeText(activity, "请输入电脑 IP 地址", Toast.LENGTH_SHORT).show();
                return;
            }
            if (!pin.isEmpty() && pin.length() != 6) {
                Toast.makeText(activity, "配对码需为 6 位数字或留空", Toast.LENGTH_SHORT).show();
                return;
            }
            shell.dialog.dismiss();
            if (onSubmit != null) {
                onSubmit.onSubmit(addr, pin);
            }
        };
        addrEdit.setOnEditorActionListener((v, actionId, event) -> {
            if (actionId == EditorInfo.IME_ACTION_NEXT) {
                pinView.focusAndShowKeyboard(activity);
                return true;
            }
            return false;
        });
        pinView.setOnDoneListener(submitAction);

        shell.card.addView(makeButtonRow(
            activity, palette,
            "取消", shell.dialog::dismiss,
            "连接", false, submitAction));
        shell.dialog.show();
        showSoftKeyboardFor(activity, addrEdit);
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
            activity, palette, "#2E7BFF", currentHex,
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
                Toast.makeText(activity, "请输入有效的 6 位十六进制颜色，例如 #2E7BFF",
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
