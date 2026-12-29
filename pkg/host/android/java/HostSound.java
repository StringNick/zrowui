package dev.zrowui.host;

import android.content.Context;
import android.content.Intent;
import android.media.AudioManager;
import android.media.AudioRecordingConfiguration;
import android.media.MediaRecorder;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import java.io.File;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import org.json.JSONException;
import org.json.JSONObject;

/** The microphone: into a file, or into words. One use at a time. It ends when the app leaves the screen, and what was taken till then is kept.
 *  Everything here runs on the UI thread. */
abstract class HostSound {
    private static HostSound now;
    /** The ask that waits for the end. */
    final long id;
    private boolean over;
    final long begun = SystemClock.elapsedRealtime();

    HostSound(long id) { this.id = id; }

    abstract void start(double maxS) throws IOException;
    /** Ends it: the answer comes from here or a little later. */
    abstract void end(boolean keep);

    static void run(long id, String op, JSONObject a) throws JSONException {
        double maxS = a.getDouble("max_s");
        String language = a.optString("language");
        boolean deviceOnly = a.optBoolean("device_only");
        HostPermission.when(id, "Microphone", () -> {
            if (now != null) { HostAsks.fail(id, new Exception("the microphone is in use")); return; }
            now = op.equals("RecordSound") ? new ToFile(id) : new ToWords(id, language, deviceOnly);
            try {
                now.start(maxS);
            } catch (IOException | RuntimeException e) {
                if (now != null && now.settle()) HostAsks.fail(id, e);
            }
        });
    }

    static void stop(long id, boolean keep) {
        if (now == null) { HostAsks.missing(id); return; }
        now.end(keep);
        HostAsks.done(id);
    }

    /** The system gives an app that is not on the screen no sound. */
    static void left() { if (now != null) now.end(true); }

    /** True for the one who may answer. */
    boolean settle() {
        if (over) return false;
        over = true;
        if (now == this) now = null;
        return true;
    }

    boolean isOver() { return over; }

    static void say(String what) { Host.event("Sound", "state", what); }

    void level(double level) {
        try {
            Host.event("Sound", "state", new JSONObject().put("Level", new JSONObject().put("level", Math.max(0, Math.min(1, level))).put("seconds", (SystemClock.elapsedRealtime() - begun) / 1000.0)));
        } catch (JSONException e) {
            throw new IllegalStateException(e);
        }
    }

    // ---- Into a file ----

    private static final class ToFile extends HostSound {
        private MediaRecorder recorder;
        private File to;
        private boolean silenced;

        ToFile(long id) { super(id); }

        private final Runnable meter = new Runnable() {
            @Override public void run() {
                if (isOver()) return;
                // What an ear hears: 0 is silence, 1 as loud as it gets. This is the highest point, which lies some 12 dB over the loudness.
                double a = recorder.getMaxAmplitude() / 32767.0;
                level((20 * Math.log10(a + 1e-5) + 38) / 50);
                Host.MAIN.postDelayed(this, 66);
            }
        };

        /** A call, or an app that is more important, has the microphone: the file goes on with silence. */
        private final AudioManager.AudioRecordingCallback others = new AudioManager.AudioRecordingCallback() {
            @Override public void onRecordingConfigChanged(List<AudioRecordingConfiguration> all) {
                AudioRecordingConfiguration mine = isOver() ? null : recorder.getActiveRecordingConfiguration();
                if (mine == null || mine.isClientSilenced() == silenced) return;
                silenced = !silenced;
                say(silenced ? "Interrupted" : "Resumed");
            }
        };

        @Override @SuppressWarnings("deprecation")
        void start(double maxS) throws IOException {
            to = HostPick.place("sound.m4a");
            recorder = Build.VERSION.SDK_INT >= 31 ? new MediaRecorder(Host.app) : new MediaRecorder();
            try {
                recorder.setAudioSource(MediaRecorder.AudioSource.MIC);
                recorder.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4);
                recorder.setAudioEncoder(MediaRecorder.AudioEncoder.AAC);
                recorder.setAudioChannels(1);
                recorder.setAudioSamplingRate(44100);
                recorder.setAudioEncodingBitRate(96000);
                recorder.setOutputFile(to);
                if (maxS > 0) recorder.setMaxDuration((int) Math.ceil(maxS * 1000));
                recorder.setOnInfoListener((r, what, extra) -> { if (what == MediaRecorder.MEDIA_RECORDER_INFO_MAX_DURATION_REACHED) end(true); });
                recorder.setOnErrorListener((r, what, extra) -> { recorder.release(); if (settle()) HostAsks.fail(id, new Exception("the recording broke off (" + what + ")")); });
                recorder.prepare();
                recorder.start();
            } catch (IOException | RuntimeException e) {
                recorder.release();
                throw e;
            }
            recorder.registerAudioRecordingCallback(Host.app.getMainExecutor(), others);
            meter.run();
        }

        @Override
        void end(boolean keep) {
            if (!settle()) return;
            recorder.unregisterAudioRecordingCallback(others);
            boolean some = true;
            try {
                recorder.stop();
            } catch (RuntimeException e) {
                // It was stopped before the first sound: the file is not one.
                some = false;
            }
            recorder.release();
            if (keep && some) { HostPick.answer(id, to); return; }
            to.delete();
            if (keep) HostAsks.fail(id, new Exception("nothing was recorded yet"));
            else HostAsks.fail(id, Host.CANCELLED);
        }
    }

    // ---- Into words ----

    static boolean hears(Context c) { return onDevice(c) || SpeechRecognizer.isRecognitionAvailable(c); }
    private static boolean onDevice(Context c) { return Build.VERSION.SDK_INT >= 31 && SpeechRecognizer.isOnDeviceRecognitionAvailable(c); }

    private static final class ToWords extends HostSound implements RecognitionListener {
        private final String language;
        private final boolean deviceOnly;
        private SpeechRecognizer listener;
        private boolean local;
        private String words = "";
        private long told;

        ToWords(long id, String language, boolean deviceOnly) { super(id); this.language = language; this.deviceOnly = deviceOnly; }

        @Override
        void start(double maxS) {
            local = onDevice(Host.app);
            if (!local && deviceOnly || !hears(Host.app)) { if (settle()) HostAsks.fail(id, Host.UNAVAILABLE); return; }
            listen();
            if (maxS > 0) Host.MAIN.postDelayed(() -> end(true), (long) (maxS * 1000));
        }

        private void listen() {
            listener = local && Build.VERSION.SDK_INT >= 31 ? SpeechRecognizer.createOnDeviceSpeechRecognizer(Host.app) : SpeechRecognizer.createSpeechRecognizer(Host.app);
            // Where the sound goes, for whoever builds the app.
            android.util.Log.i("zrowui", local ? "speech to text: on the device" : "speech to text: the service of the system, which may use the network");
            listener.setRecognitionListener(this);
            Intent i = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)
                .putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true).putExtra(RecognizerIntent.EXTRA_CALLING_PACKAGE, Host.app.getPackageName());
            if (!language.isEmpty()) i.putExtra(RecognizerIntent.EXTRA_LANGUAGE, language);
            listener.startListening(i);
        }

        @Override
        void end(boolean keep) {
            if (isOver()) return;
            if (!keep) { if (settle()) { listener.cancel(); listener.destroy(); HostAsks.fail(id, Host.CANCELLED); } return; }
            listener.stopListening();
            // The last words may take a moment. Without them there is what was heard before.
            Host.MAIN.postDelayed(this::heardAll, 3000);
        }

        private void heardAll() {
            if (!settle()) return;
            listener.destroy();
            HostAsks.reply(id, "Text", "text", words);
        }

        private boolean take(Bundle b) {
            ArrayList<String> all = b == null ? null : b.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
            if (all == null || all.isEmpty() || all.get(0).isEmpty()) return false;
            words = all.get(0);
            return true;
        }

        @Override public void onPartialResults(Bundle b) { if (!isOver() && take(b)) Host.event("Heard", "text", words); }
        @Override public void onResults(Bundle b) { if (isOver()) return; if (take(b)) Host.event("Heard", "text", words); heardAll(); }

        @Override
        public void onRmsChanged(float db) {
            long t = SystemClock.elapsedRealtime();
            if (isOver() || t - told < 66) return;
            told = t;
            // From about -2 to 10, says the service of the system.
            level((db + 2) / 12);
        }

        @Override
        public void onError(int e) {
            if (isOver()) return;
            // That nothing was said is no error, and one with words before it is an end like any other.
            if (e == SpeechRecognizer.ERROR_NO_MATCH || e == SpeechRecognizer.ERROR_SPEECH_TIMEOUT || !words.isEmpty()) { heardAll(); return; }
            boolean noWords = e == SpeechRecognizer.ERROR_LANGUAGE_NOT_SUPPORTED || e == SpeechRecognizer.ERROR_LANGUAGE_UNAVAILABLE;
            // The device has no words of this language; the service of the system may.
            if (noWords && local && !deviceOnly && SpeechRecognizer.isRecognitionAvailable(Host.app)) { local = false; listener.destroy(); listen(); return; }
            if (!settle()) return;
            listener.destroy();
            if (noWords) HostAsks.fail(id, Host.UNAVAILABLE);
            else if (e == SpeechRecognizer.ERROR_INSUFFICIENT_PERMISSIONS) HostAsks.fail(id, Host.DENIED);
            else HostAsks.fail(id, new Exception(e == SpeechRecognizer.ERROR_NETWORK || e == SpeechRecognizer.ERROR_NETWORK_TIMEOUT ? "speech to text needs the network here" : "speech to text error " + e));
        }

        // From here on it hears; not every service says how loud it is.
        @Override public void onReadyForSpeech(Bundle b) { if (!isOver()) level(0); }
        @Override public void onBeginningOfSpeech() {}
        @Override public void onBufferReceived(byte[] b) {}
        @Override public void onEndOfSpeech() {}
        @Override public void onEvent(int type, Bundle b) {}
    }
}
