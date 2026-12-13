package com.awrecomp.android;

import android.content.pm.ActivityInfo;
import android.os.Bundle;
import android.system.Os;
import android.util.Log;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import org.libsdl.app.SDLActivity;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;

public class MainActivity extends SDLActivity {
    private static final String TAG = "AWRECOMP";
    // Mesa Turnip for Adreno 8xx (Android HAL module), the driver XDroid360 ships
    // and picks on Adreno 7xx/8xx: the phone's own driver misrenders Xenia's
    // shaders there. Loaded through adrenotools from the extracted native libs.
    private static final String TURNIP = "libvulkan_turnip_gen8.so";
    /** aw-nr launcher: the content URI of the picked disc image, read in place by the game. */
    static final String EXTRA_ISO = "iso";
    // Open for the game's lifetime: the game maps the image through /proc/self/fd/N.
    private android.os.ParcelFileDescriptor isoFile;
    private VirtualPadView pad;
    private android.hardware.input.InputManager.InputDeviceListener gamepadListener;

    private boolean isNr() {
        return getPackageName().endsWith(".nr");
    }

    @Override
    protected void onCreate(Bundle state) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        if (isNr()) {
            // The game runs at 30 FPS (frame_rate_limit): a faster panel only makes SurfaceFlinger
            // compose, and the display draw power, more than once per game frame.
            android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.preferredRefreshRate = 30f;
            getWindow().setAttributes(lp);
        }
        File root = getExternalFilesDir(null);
        if (root == null) root = getFilesDir();
        if (root != null) {
            root.mkdirs();
            try {
                // SDK loads librexgpu-xenosd.so from REX_APP_FOLDER; keep it at
                // nativeLibraryDir, and put data/config in the external files dir.
                Os.setenv("REX_APP_FOLDER", getApplicationInfo().nativeLibraryDir, true);
                Os.setenv("AWRECOMP_FILES", root.getAbsolutePath(), true);
                // The game's 4x MSAA, read by the sub_8226A398 hook: on by default in the nr
                // flavor, off elsewhere; am start ... --ez aa true/false overrides.
                boolean aa = getIntent() != null && getIntent().getBooleanExtra("aa", isNr());
                Os.setenv("AWRECOMP_ANTIALIASING", aa ? "1" : "0", true);
                String iso = getIntent() != null ? getIntent().getStringExtra(EXTRA_ISO) : null;
                Os.unsetenv("AWRECOMP_ISO");
                if (iso != null && isNr()) {
                    isoFile = getContentResolver().openFileDescriptor(android.net.Uri.parse(iso), "r");
                    if (isoFile != null) {
                        Os.setenv("AWRECOMP_ISO", "/proc/self/fd/" + isoFile.getFd(), true);
                        Log.i(TAG, "disc image " + iso + " as fd " + isoFile.getFd());
                    }
                }
            } catch (Exception e) {
                Log.w(TAG, "env", e);
            }
            File game = new File(root, "game");
            game.mkdirs();
            File cfg = new File(root, "awrecomp.toml");
            // Keep an edited config across launches; only seed the defaults.
            if (cfg.exists()) {
                super.onCreate(state);
                installTouchControls();
                return;
            }
            try (FileWriter w = new FileWriter(cfg)) {
                w.write("game_data_root = \"" + game.getAbsolutePath() + "\"\n");
                w.write("gpu_plugin = \"xenos\"\n");
                w.write("log_file = \"" + new File(root, "awrecomp.log").getAbsolutePath() + "\"\n");
                // 24 frames (~64 ms) of reserve: the guest can stall while the
                // phone compiles shaders or loads a level without crackling.
                w.write("audio_sdl_bomba_cola = 24\n");
                // Alan Wake reads small resolves back on the CPU (auto
                // exposure); the large scene and shadow resolves do not need
                // the ~110 MB/frame full readback.
                w.write("readback_resolve = \"fast\"\n");
                // Classic render passes were faster than VK_KHR_dynamic_rendering
                // on Adreno; aw-nr on Turnip measured dynamic rendering 2.9 ms/frame
                // faster (aw-nr-22) and needs it for in-pass copies. Point sprites
                // expanded in the vertex shader avoid the slow Adreno geometry shader path.
                w.write("vulkan_dynamic_rendering = " + (isNr() ? "true" : "false") + "\n");
                w.write("vulkan_force_expand_point_sprites_in_vs = true\n");
                // Keep the phone from running menus at 60 FPS and throttling
                // before gameplay; 30 FPS is the thermal sweet spot.
                w.write("frame_rate_limit = 30\n");
            } catch (Exception e) {
                Log.w(TAG, "config", e);
            }
        }
        super.onCreate(state);
        installTouchControls();
    }

    // aw-nr: the game reads no motion sensor; SDL would keep the accelerometer streaming at
    // 100 Hz (SENSOR_DELAY_GAME) for its whole run.
    @Override
    protected org.libsdl.app.SDLSurface createSDLSurface(android.content.Context context) {
        if (!isNr()) {
            return super.createSDLSurface(context);
        }
        return new org.libsdl.app.SDLSurface(context) {
            @Override
            protected void enableSensor(int sensortype, boolean enabled) {
                if (sensortype != android.hardware.Sensor.TYPE_ACCELEROMETER) {
                    super.enableSensor(sensortype, enabled);
                }
            }
        };
    }

    // Vulkan driver: Turnip on Adreno 7xx/8xx when the APK carries it, else the
    // phone's own. A launch can pick one (am start ... --es driver system|turnip).
    @Override
    protected String[] getArguments() {
        String libDir = getApplicationInfo().nativeLibraryDir;
        String asked = getIntent() != null ? getIntent().getStringExtra("driver") : null;
        String gpu = gpuModel();
        boolean turnip = new File(libDir, TURNIP).isFile() && (asked != null
                ? asked.equals("turnip") : gpu.startsWith("Adreno8") || gpu.startsWith("Adreno7"));
        Log.i(TAG, "Vulkan driver: " + (turnip ? TURNIP : "system") + " (GPU " + gpu + ")");
        java.util.ArrayList<String> args = new java.util.ArrayList<>();
        if (turnip) {
            args.add("--android_native_lib_dir=" + libDir);
            args.add("--android_tmp_dir=" + getCacheDir().getAbsolutePath());
            args.add("--android_gpu_driver_dir=" + libDir);
            args.add("--android_gpu_driver_name=" + TURNIP);
        }
        // aw-nr self check from adb: am start ... --es awnr_check shadow|takeover|off
        for (String key : new String[] {"awnr_check", "awnr_check_frames", "awnr_clear_kinds", "awnr_census", "awnr_dont_care_load", "awnr_fast_mul", "awnr_inpass_copy", "awnr_pin_threads", "awnr_adpf", "awnr_adpf_hot_fps", "awnr_adpf_test_headroom", "awnr_native_hdr_pass", "awnr_pass_profile", "awnr_preload_resolved", "awnr_native_ps", "awnr_render_scale", "awnr_tex_bias_skip_ui", "texture_lod_bias", "dump_shaders", "vulkan_dynamic_rendering", "vulkan_validation_enabled"}) {
            String value = getIntent() != null ? getIntent().getStringExtra(key) : null;
            if (value != null) args.add("--" + key + "=" + value);
        }
        // aw-nr: dynamic rendering (in-pass copies, 2.9 ms/frame faster on Turnip) also when an
        // older seeded config still turns it off; an adb extra above wins.
        // aw-nr: only errors in the log while playing (pipeline creation, file probes and the like
        // were info/warning lines written to the SD card); the adb self check keeps its info lines.
        if (isNr() && (getIntent() == null || getIntent().getStringExtra("awnr_check") == null)) {
            args.add("--log_level=error");
        }
        if (isNr() && (getIntent() == null || getIntent().getStringExtra("vulkan_dynamic_rendering") == null)) {
            args.add("--vulkan_dynamic_rendering=true");
        }
        return args.toArray(new String[0]);
    }

    private static String gpuModel() {
        try (BufferedReader r = new BufferedReader(new FileReader("/sys/class/kgsl/kgsl-3d0/gpu_model"))) {
            String line = r.readLine();
            return line != null ? line.trim() : "";
        } catch (Exception e) {
            return "";
        }
    }

    private void installTouchControls() {
        ViewGroup contentRoot = findViewById(android.R.id.content);
        android.view.View controls;
        if (isNr()) {  // aw-nr: XDroid360's on-screen pad, which steps aside for a physical gamepad
            pad = new VirtualPadView(this);
            controls = pad;
            watchGamepads();
        } else {
            controls = new TouchControlsView(this);
        }
        contentRoot.addView(controls, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT,
                Gravity.FILL));
    }

    // A physical gamepad (Bluetooth or USB) reaches the game through SDL; while one is connected
    // and used the on-screen pad hides, and a touch on the screen brings it back (from XDroid360).
    private static boolean fromGamepad(int source) {
        return (source & android.view.InputDevice.SOURCE_GAMEPAD) == android.view.InputDevice.SOURCE_GAMEPAD
                || (source & android.view.InputDevice.SOURCE_JOYSTICK) == android.view.InputDevice.SOURCE_JOYSTICK;
    }

    private static boolean isGamepad(android.view.InputDevice device) {
        return device != null && !device.isVirtual() && fromGamepad(device.getSources());
    }

    private static boolean anyGamepad() {
        for (int id : android.view.InputDevice.getDeviceIds()) {
            if (isGamepad(android.view.InputDevice.getDevice(id))) return true;
        }
        return false;
    }

    private void watchGamepads() {
        android.hardware.input.InputManager input = getSystemService(android.hardware.input.InputManager.class);
        if (input == null) return;
        gamepadListener = new android.hardware.input.InputManager.InputDeviceListener() {
            @Override public void onInputDeviceAdded(int id) {
                if (isGamepad(android.view.InputDevice.getDevice(id))) pad.setGamepadInUse(true);
            }
            @Override public void onInputDeviceRemoved(int id) {
                if (!anyGamepad()) pad.setGamepadInUse(false);
            }
            @Override public void onInputDeviceChanged(int id) { }
        };
        input.registerInputDeviceListener(gamepadListener,
                new android.os.Handler(android.os.Looper.getMainLooper()));
        if (anyGamepad()) pad.setGamepadInUse(true);
    }

    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        if (pad != null && fromGamepad(event.getSource())) pad.setGamepadInUse(true);
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(android.view.MotionEvent event) {
        if (pad != null && fromGamepad(event.getSource())) pad.setGamepadInUse(true);
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    protected void onDestroy() {
        android.hardware.input.InputManager input = getSystemService(android.hardware.input.InputManager.class);
        if (input != null && gamepadListener != null) input.unregisterInputDeviceListener(gamepadListener);
        super.onDestroy();
    }

    // SDL asks the activity for an orientation based on the window size.
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
    }
}
