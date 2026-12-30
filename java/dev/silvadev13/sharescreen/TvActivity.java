// SPDX-License-Identifier: GPL-3.0-only
package dev.silvadev13.sharescreen;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.InputFilter;
import android.text.InputType;
import android.text.TextWatcher;
import android.text.method.DigitsKeyListener;
import android.view.Gravity;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.Arrays;

/** Só recebe, com o controle remoto e sem Vulkan. Mesmas cores do tema escuro da outra interface. */
public class TvActivity extends Activity {
    static {
        System.loadLibrary("sharescreen");
    }

    private static final int PAGE = 0xFF231E26, ITEM = 0xFF3D3741, FOCUS = 0xFFDAB9FF;
    private static final int TEXT = 0xFFE9E0EB, SOFT = 0xFFCDC3D1, ON_FOCUS = 0xFF4A0080;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable refresh = this::refresh;
    private LinearLayout devices;
    private TextView message;
    private String[] shown;

    private static native void search(boolean on);
    private static native String[] found();
    private static native String result(); // como a última vez terminou, ou null

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout page = column();
        page.setPadding(dp(56), dp(32), dp(56), dp(32)); // as bordas de uma TV podem não aparecer
        page.addView(text("ShareScreen", 28, TEXT));
        message = text("", 16, FOCUS);
        page.addView(message);
        page.addView(text("Aparelhos por perto", 18, TEXT));
        devices = column();
        page.addView(devices);
        page.addView(text("Se ele não aparecer", 18, TEXT));
        page.addView(button("Digitar o endereço IP", () ->
                ask("Endereço IP que o celular mostra", "0123456789.", 15, ip -> askCode(ip, ip))));
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(PAGE);
        scroll.setFillViewport(true);
        scroll.addView(page);
        setContentView(scroll);
    }

    @Override
    protected void onStart() {
        super.onStart();
        String ended = result();
        message.setText(ended == null ? "" : ended);
        search(true);
        refresh();
    }

    @Override
    protected void onStop() {
        handler.removeCallbacks(refresh);
        search(false);
        super.onStop();
    }

    private void refresh() {
        String[] now = found();
        handler.postDelayed(refresh, 500);
        if (Arrays.equals(now, shown)) // refazer a lista tiraria o foco do lugar
            return;
        shown = now;
        boolean focused = devices.hasFocus();
        devices.removeAllViews();
        if (now.length == 0)
            devices.addView(text("Procurando… No celular, na mesma rede, abra o ShareScreen e toque em Transmitir a tela.",
                    16, SOFT));
        for (int i = 0; i < now.length; i += 2) {
            String name = now[i], ip = now[i + 1];
            devices.addView(button(name + "\n" + ip, () -> askCode(name, ip)));
        }
        if (now.length > 0 && (focused || message.getText().length() == 0))
            devices.getChildAt(0).requestFocus();
    }

    private void askCode(String name, String ip) {
        ask("Código de 6 números que aparece em " + name, "0123456789", 6, code ->
                startActivity(new Intent(this, PlayerActivity.class).putExtra("target", ip).putExtra("code", code)));
    }

    private interface Answer {
        void got(String text);
    }

    private void ask(String title, String digits, int max, Answer answer) {
        EditText field = new EditText(this);
        field.setInputType(InputType.TYPE_CLASS_NUMBER);
        field.setKeyListener(DigitsKeyListener.getInstance(digits));
        field.setFilters(new InputFilter[] { new InputFilter.LengthFilter(max) });
        field.setTextSize(28);
        LinearLayout around = column();
        around.setPadding(dp(20), dp(8), dp(20), 0);
        around.addView(field);
        AlertDialog d = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle(title)
                .setView(around)
                .setPositiveButton("Conectar", (dialog, which) -> answer.got(field.getText().toString()))
                .setNegativeButton("Cancelar", null)
                .create();
        d.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        d.show();
        field.setOnEditorActionListener((v, action, event) -> d.getButton(AlertDialog.BUTTON_POSITIVE).performClick());
        if (max == 6)
            field.addTextChangedListener(new TextWatcher() {
                @Override
                public void beforeTextChanged(CharSequence s, int start, int count, int after) {
                }

                @Override
                public void onTextChanged(CharSequence s, int start, int before, int count) {
                }

                @Override
                public void afterTextChanged(Editable s) { // completar o código já basta
                    if (s.length() == 6) {
                        d.dismiss();
                        answer.got(s.toString());
                    }
                }
            });
        field.requestFocus();
    }

    // ---- peças ----

    private int dp(int n) {
        return Math.round(n * getResources().getDisplayMetrics().density);
    }

    private LinearLayout column() {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        return c;
    }

    private TextView text(String s, int size, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(size);
        t.setTextColor(color);
        t.setPadding(0, dp(8), 0, dp(8));
        return t;
    }

    private Button button(String label, Runnable action) {
        int[] focused = { android.R.attr.state_focused };
        StateListDrawable back = new StateListDrawable();
        back.addState(focused, rounded(FOCUS));
        back.addState(new int[0], rounded(ITEM));
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(18);
        b.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
        b.setTextColor(new ColorStateList(new int[][] { focused, {} }, new int[] { ON_FOCUS, TEXT }));
        b.setBackground(back);
        b.setStateListAnimator(null);
        b.setPadding(dp(24), dp(12), dp(24), dp(12));
        b.setOnClickListener(v -> action.run());
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(
                Math.min(dp(480), getResources().getDisplayMetrics().widthPixels - dp(112)), -2);
        p.bottomMargin = dp(8);
        b.setLayoutParams(p);
        return b;
    }

    private GradientDrawable rounded(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(20));
        return d;
    }
}
