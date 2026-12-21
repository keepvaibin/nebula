// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

/**
 * Android's back (the gesture or the button) as the game takes it. From Android 13 the app says it handles back with
 * an OnBackInvokedCallback (android:enableOnBackInvokedCallback, predictive back): the system no longer sends the
 * key, so the callback hands the game the back key itself, a press and a release, as the key came before (SDL's
 * AC_BACK: the HOME button, or back in an open menu). While the touch controls are being arranged back is the phone's own
 * Cancel. Below Android 13 the key still comes as a key. Free of Android's classes, under BackGestureTest.
 */
final class BackGesture {
    private BackGesture() {}

    /** android.view.KeyEvent.KEYCODE_BACK. */
    static final int KEYCODE_BACK = 4;
    /** The API level OnBackInvokedDispatcher came with. */
    static final int FIRST_SDK = 33;

    interface Sink {
        void finishArranging();

        void key(int keyCode, boolean down);
    }

    /** Whether back arrives through the callback (else as a key) at this API level. */
    static boolean predictive(int sdk) {
        return sdk >= FIRST_SDK;
    }

    /** One back from the callback. */
    static void deliver(boolean arranging, Sink sink) {
        if (arranging) {
            sink.finishArranging();
            return;
        }
        sink.key(KEYCODE_BACK, true);
        sink.key(KEYCODE_BACK, false);
    }
}
