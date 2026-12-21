// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
package dev.nebula.galaxy;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;

// The game's place among the phone's sounds (AudioManager's audio focus), as the iOS host's audio session is: another app's
// music stops while the game is in sight; a call, an alarm or another app's sound silences the game and stops it at its HOME
// Menu, and the sound comes back when that ends; headphones taken out stop it there too, before it plays on the speaker.
// Lowering the game under a short sound (a navigation prompt) is the system's (API 26 and later).
final class SoundFocus {
    interface Game {
        // The game's sound is heard, or not (any thread).
        void silent(boolean silent);

        // Stop at the HOME Menu.
        void stop();
    }

    // What a change of the focus asks (a listener's AUDIOFOCUS_*).
    static boolean silences(int change) {
        return change == AudioManager.AUDIOFOCUS_LOSS || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT;
    }

    private final Context context;
    private final Game game;
    private AudioManager manager;  // both made at the first start: an activity has no system services before its onCreate
    private AudioFocusRequest request;
    private boolean started;
    private boolean held;  // the system gave the focus and has not taken it
    private boolean promised;  // it is another's for now and comes back by itself

    private final BroadcastReceiver noisy = new BroadcastReceiver() {
        @Override
        public void onReceive(Context from, Intent intent) {
            if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                game.stop();
            }
        }
    };

    SoundFocus(Context context, Game game) {
        this.context = context;
        this.game = game;
    }

    // The game is in sight (the activity's start). On the main thread, as every call here.
    void start() {
        if (started) {
            return;
        }
        if (manager == null) {
            manager = context.getSystemService(AudioManager.class);
            request = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build())
                .setAcceptsDelayedFocusGain(true)
                .setOnAudioFocusChangeListener(this::changed)
                .build();
        }
        started = true;
        context.registerReceiver(noisy, new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY));
        take();
    }

    // The player is at the game's window again: a focus another app took for good is asked for.
    void take() {
        if (!started || held || promised) {
            return;
        }
        final int answer = manager.requestAudioFocus(request);
        held = answer == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        promised = answer == AudioManager.AUDIOFOCUS_REQUEST_DELAYED;
        game.silent(!held);
    }

    // Out of sight: the others' sound comes back.
    void stop() {
        if (!started) {
            return;
        }
        started = false;
        held = false;
        promised = false;
        context.unregisterReceiver(noisy);
        manager.abandonAudioFocusRequest(request);
    }

    private void changed(int change) {
        if (!started) {
            return;
        }
        if (change == AudioManager.AUDIOFOCUS_GAIN) {
            held = true;
            promised = false;
            game.silent(false);
        } else if (silences(change)) {
            final boolean was = held;
            held = false;
            promised = change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT;
            game.silent(true);
            if (was) {
                game.stop();
            }
        }
    }
}
