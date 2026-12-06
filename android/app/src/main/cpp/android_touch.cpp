// Adapted from codepdbh/nfsmw-android (5f581c6). SPDX-License-Identifier: GPL-3.0-only
#include <jni.h>

#include <cstdio>

#include <rex/input/sdl/sdl_input_driver.h>

extern "C" JNIEXPORT void JNICALL
Java_com_awrecomp_android_TouchControlsView_nativeSetTouchState(
    JNIEnv*, jclass, jint buttons, jint left_x, jint left_y, jint right_x, jint right_y,
    jint left_trigger, jint right_trigger) {
  rex_sdl_set_touch_gamepad_state(static_cast<uint16_t>(buttons), static_cast<int16_t>(left_x),
                                  static_cast<int16_t>(left_y), static_cast<int16_t>(right_x),
                                  static_cast<int16_t>(right_y), static_cast<uint8_t>(left_trigger),
                                  static_cast<uint8_t>(right_trigger));
}

// The on-screen gamepad ported from XDroid360 (VirtualPadView, MIT): sticks -1..1 with Y up,
// triggers 0..1, merged with a physical pad like the touch controls above.
extern "C" JNIEXPORT void JNICALL Java_com_awrecomp_android_VirtualPad_nativeSetState(
    JNIEnv*, jclass, jint buttons, jfloat left_x, jfloat left_y, jfloat right_x, jfloat right_y,
    jfloat left_trigger, jfloat right_trigger) {
  auto axis = [](float v) {
    return static_cast<int16_t>(v < -1.0f ? -32767 : v > 1.0f ? 32767 : v * 32767.0f);
  };
  auto trigger = [](float v) {
    return static_cast<uint8_t>(v < 0.0f ? 0 : v > 1.0f ? 255 : v * 255.0f + 0.5f);
  };
  rex_sdl_set_touch_gamepad_state(static_cast<uint16_t>(buttons), axis(left_x), axis(left_y),
                                  axis(right_x), axis(right_y), trigger(left_trigger),
                                  trigger(right_trigger));
}
