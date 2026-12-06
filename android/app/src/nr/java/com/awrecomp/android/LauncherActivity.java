package com.awrecomp.android;

import android.app.Activity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.ColorStateList;
import android.database.Cursor;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.FileInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;

/** aw-nr launcher: pick the player's Alan Wake disc image (.iso); the game reads it in place. */
public class LauncherActivity extends Activity {
    private static final int PICK = 1;
    private static final String PREFS = "launcher", KEY_ISO = "iso";
    static final String ALAN_WAKE_TITLE_ID = "4D530805";

    // Night blue-black with one warm accent: the flashlight colour, same as the app icon.
    private static final int BG = 0xFF0B1020, INK = 0xFFE8E6DF, MUTED = 0xFFA9B1C4,
            WARM = 0xFFF2C14E, WARM_PRESSED = 0xFFD9A93A, ON_WARM = 0xFF14110A, ERROR = 0xFFFF9A8A;

    private TextView fileName, status;
    private Button play, pick;
    private Uri iso;
    private float dp;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        dp = getResources().getDisplayMetrics().density;
        getWindow().setStatusBarColor(BG);
        getWindow().setNavigationBarColor(BG);

        // Portrait: title and file state up top, actions at the bottom within thumb reach.
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        row.setPadding(px(28), px(96), px(28), px(40));

        LinearLayout text = new LinearLayout(this);
        text.setOrientation(LinearLayout.VERTICAL);
        TextView title = label("Alan Wake", 40, INK);
        title.setTypeface(Typeface.create(Typeface.SERIF, Typeface.BOLD));
        TextView tag = label("NR \u00B7 renderer native untuk Android", 14, WARM);
        tag.setPadding(0, px(4), 0, px(28));
        fileName = label("", 17, INK);
        fileName.setTypeface(Typeface.DEFAULT_BOLD);
        status = label("", 15, MUTED);
        status.setPadding(0, px(6), 0, 0);
        status.setLineSpacing(0, 1.2f);
        text.addView(title);
        text.addView(tag);
        text.addView(fileName);
        text.addView(status);

        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.VERTICAL);
        play = button("Mainkan");
        play.setOnClickListener(v -> {
            Intent i = new Intent(this, MainActivity.class);
            i.putExtra(MainActivity.EXTRA_ISO, iso.toString());
            startActivity(i);
        });
        pick = button("Pilih file .iso");
        pick.setOnClickListener(v -> {
            Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            i.setType("*/*");
            startActivityForResult(i, PICK);
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(56));
        actions.addView(play, lp);
        LinearLayout.LayoutParams lp2 = new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, px(56));
        lp2.topMargin = px(12);
        actions.addView(pick, lp2);

        row.addView(text);
        row.addView(new View(this), new LinearLayout.LayoutParams(1, px(32), 1));
        row.addView(actions, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        // Scrolls only when a large font scale makes the content taller than the screen.
        ScrollView root = new ScrollView(this);
        root.setFillViewport(true);
        root.setVerticalScrollBarEnabled(false);
        root.setBackground(new Beam());
        root.addView(row, new ScrollView.LayoutParams(ScrollView.LayoutParams.MATCH_PARENT,
                ScrollView.LayoutParams.MATCH_PARENT));
        setContentView(root);

        String saved = prefs().getString(KEY_ISO, null);
        show(saved != null ? Uri.parse(saved) : null);
    }

    private int px(float v) {
        return Math.round(v * dp);
    }

    private TextView label(String s, float sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        return t;
    }

    private Button button(String s) {
        Button b = new Button(this);
        b.setText(s);
        b.setAllCaps(false);
        b.setTextSize(17);
        b.setTypeface(Typeface.DEFAULT_BOLD);
        b.setStateListAnimator(null);
        return b;
    }

    /** Primary: warm fill, the one focal action. Secondary: outline. Focus ring for gamepad/keyboard. */
    private void style(Button b, boolean primary) {
        GradientDrawable shape = new GradientDrawable();
        shape.setCornerRadius(px(6));
        if (primary) {
            shape.setColor(new ColorStateList(new int[][] {{android.R.attr.state_pressed}, {}},
                    new int[] {WARM_PRESSED, WARM}));
            b.setTextColor(ON_WARM);
        } else {
            shape.setColor(0x00000000);
            shape.setStroke(px(1), MUTED);
            b.setTextColor(INK);
        }
        GradientDrawable focus = new GradientDrawable();
        focus.setCornerRadius(px(8));
        focus.setStroke(px(2), INK);
        android.graphics.drawable.StateListDrawable ring = new android.graphics.drawable.StateListDrawable();
        ring.addState(new int[] {android.R.attr.state_focused}, focus);
        android.graphics.drawable.LayerDrawable layers = new android.graphics.drawable.LayerDrawable(
                new Drawable[] {new RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), shape, null), ring});
        b.setBackground(layers);
    }

    private SharedPreferences prefs() {
        return getSharedPreferences(PREFS, MODE_PRIVATE);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK || result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        try {
            getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (SecurityException e) {
            // Still readable for this session.
        }
        show(uri);
    }

    /** Checks the image off the UI thread; a valid one is remembered for the next launch. */
    private void show(Uri uri) {
        iso = null;
        play.setVisibility(View.GONE);
        if (uri == null) {
            setState("Belum ada file dipilih",
                    "Pilih image disc Alan Wake (Xbox 360, .iso) dari penyimpanan HP. Game dibaca langsung dari file itu, tanpa diekstrak.",
                    MUTED, "Pilih file .iso");
            return;
        }
        String name = displayName(uri);
        setState(name, "Memeriksa file\u2026", MUTED, "Pilih file .iso");
        pick.setEnabled(false);
        pick.setAlpha(0.5f);
        new Thread(() -> {
            String problem = check(uri);
            runOnUiThread(() -> {
                pick.setEnabled(true);
                pick.setAlpha(1f);
                if (problem != null) {
                    setState(name, problem, ERROR, "Pilih file lain");
                    return;
                }
                iso = uri;
                prefs().edit().putString(KEY_ISO, uri.toString()).apply();
                setState(name, "Image Alan Wake terdeteksi. Siap dimainkan.", MUTED, "Ganti file .iso");
                play.setVisibility(View.VISIBLE);
                play.requestFocus();
            });
        }).start();
    }

    private void setState(String file, String message, int color, String pickText) {
        fileName.setText(file);
        status.setText(message);
        status.setTextColor(color);
        pick.setText(pickText);
        style(pick, iso == null);
        style(play, true);
        if (iso == null) pick.requestFocus();
    }

    /** A soft flashlight beam from the top-left corner: the icon's motif behind the text. */
    private static final class Beam extends Drawable {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();

        @Override
        public void draw(Canvas c) {
            float w = getBounds().width(), h = getBounds().height();
            c.drawColor(BG);
            path.reset();
            path.moveTo(0, 0);
            path.lineTo(w * 0.55f, h * 0.75f);
            path.lineTo(w, h * 0.55f);
            path.lineTo(w * 0.2f, 0);
            path.close();
            // At most 19% warm over BG where text sits: secondary text keeps >= 5.9:1.
            paint.setShader(new LinearGradient(0, 0, w * 0.8f, h * 0.65f, 0x30F2C14E, 0x00F2C14E,
                    Shader.TileMode.CLAMP));
            c.drawPath(path, paint);
        }

        @Override public void setAlpha(int a) {}
        @Override public void setColorFilter(ColorFilter f) {}
        @Override public int getOpacity() { return PixelFormat.OPAQUE; }
    }

    private String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME},
                null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception e) {
            // fall through
        }
        return uri.getLastPathSegment();
    }

    /** null when the file is an Alan Wake disc image, else why not. */
    private String check(Uri uri) {
        try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r");
             FileInputStream in = new FileInputStream(pfd.getFileDescriptor())) {
            String id = titleId(in.getChannel());
            if (id == null) return "Bukan image disc Xbox 360 (XDVDFS) atau default.xex tidak ada.";
            if (!id.equals(ALAN_WAKE_TITLE_ID)) return "Ini game lain (title ID " + id + "), bukan Alan Wake.";
            return null;
        } catch (IOException | SecurityException | NullPointerException e) {
            return "File tidak bisa dibaca: " + e.getMessage();
        }
    }

    // XDVDFS: sector 32 of the game partition holds the magic and the root folder table; folder
    // entries form a binary tree (left/right subtree offsets in 4-byte units).
    private static final long[] PARTITIONS = {0x0L, 0x18300000L, 0xFD90000L, 0x2080000L};

    static String titleId(FileChannel ch) throws IOException {
        for (long base : PARTITIONS) {
            ByteBuffer h = read(ch, base + 32 * 2048L, 28);
            if (h == null || !new String(h.array(), 0, 20, StandardCharsets.US_ASCII)
                    .equals("MICROSOFT*XBOX*MEDIA")) {
                continue;
            }
            long rootSector = h.getInt(20) & 0xFFFFFFFFL;
            int rootSize = h.getInt(24);
            if (rootSize <= 0 || rootSize > (16 << 20)) return null;
            ByteBuffer table = read(ch, base + rootSector * 2048L, rootSize);
            if (table == null) return null;
            long[] xex = find(table, 0, 0);
            if (xex == null) return null;
            ByteBuffer x = read(ch, base + xex[0] * 2048L, (int) Math.min(xex[1], 1 << 16));
            if (x == null || x.limit() < 24) return null;
            x.order(ByteOrder.BIG_ENDIAN);
            if (x.getInt(0) != 0x58455832) return null;  // "XEX2"
            int count = x.getInt(20);
            for (int i = 0; i < count && 32 + 8 * i <= x.limit(); i++) {
                int key = x.getInt(24 + 8 * i), value = x.getInt(28 + 8 * i);
                if (key == 0x00040006 && value >= 0 && value + 16 <= x.limit()) {
                    return String.format("%08X", x.getInt(value + 12));
                }
            }
            return null;
        }
        return null;
    }

    /** {sector, size} of default.xex in the root folder, or null. */
    private static long[] find(ByteBuffer t, int offset, int depth) {
        int at = offset * 4;
        if (depth > 64 || at + 14 > t.limit()) return null;
        int left = t.getShort(at) & 0xFFFF, right = t.getShort(at + 2) & 0xFFFF;
        long sector = t.getInt(at + 4) & 0xFFFFFFFFL, size = t.getInt(at + 8) & 0xFFFFFFFFL;
        int nameLength = t.get(at + 13) & 0xFF;
        if (at + 14 + nameLength > t.limit()) return null;
        String name = new String(t.array(), at + 14, nameLength, StandardCharsets.US_ASCII);
        if (name.equalsIgnoreCase("default.xex")) return new long[] {sector, size};
        for (int child : new int[] {left, right}) {
            if (child != 0 && child != 0xFFFF) {
                long[] r = find(t, child, depth + 1);
                if (r != null) return r;
            }
        }
        return null;
    }

    private static ByteBuffer read(FileChannel ch, long position, int size) throws IOException {
        if (position + size > ch.size()) return null;
        ByteBuffer b = ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN);
        while (b.hasRemaining()) {
            if (ch.read(b, position + b.position()) < 0) return null;
        }
        b.flip();
        return b;
    }
}
