package org.omarchy.mobile.keyboard;

import android.inputmethodservice.InputMethodService;
import android.provider.Settings;
import android.text.InputType;
import android.util.Log;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;

import org.json.JSONException;
import org.json.JSONObject;

/**
 * Android's input method on the phone, standing in for the phone's own
 * keyboard. When a text field takes focus Android shows this keyboard: an
 * empty view as tall as the phone's keyboard, so the app lays itself out
 * above the keys. It logs "shown" and "hidden" (tag OmarchyKeyboard), which
 * waydroid-container.sh's watcher passes to the shell, and the shell shows
 * the phone's keyboard over the bottom of the app while it is shown. (With
 * Waydroid's per-app windows it had a window of its own, waydroid.InputMethod;
 * in single-window mode it is drawn into the app's window.) Keys reach the
 * app as hardware keys through Waydroid's Wayland keyboard, which this method
 * passes through untouched.
 *
 * The height, in dp (the shell's logical pixels at Android's 480 dpi), is the
 * global setting omarchy_keyboard_height, which waydroid-container.sh sets
 * from the phone's keyboard settings at each start.
 *
 * The field: as an editor starts and at each change of its text or cursor it
 * logs "field {json}" in the phone keyboard's terms (text-input-v3's purpose
 * and hints, as vkbd reports Wayland fields): the purpose from the input type,
 * the text before the cursor (64 characters, never in a password field),
 * Android's own answer for a capital at the cursor (getCursorCapsMode, which
 * follows the field's flags) and whether the app wants no suggestions. The
 * watcher passes it to the phone's keyboard, which capitalises and corrects
 * from it (keyboard/README.md). The log stays inside Android and the session's
 * runtime directory.
 */
public class BridgeIme extends InputMethodService {
    private static final int DEFAULT_HEIGHT_DP = 348; // strip 44 + keys 280 + navigation 24
    private static final String TAG = "OmarchyKeyboard";
    // For HideReceiver: the running input method, if any.
    static volatile BridgeIme instance;

    @Override
    public void onCreate() {
        super.onCreate();
        instance = this;
    }

    @Override
    public View onCreateInputView() {
        int dp = Settings.Global.getInt(getContentResolver(), "omarchy_keyboard_height", DEFAULT_HEIGHT_DP);
        if (dp < 100 || dp > 700)
            dp = DEFAULT_HEIGHT_DP;
        final int px = Math.round(dp * getResources().getDisplayMetrics().density);
        // The height is the view's own measure. setInputView gives the view
        // MATCH_PARENT x WRAP_CONTENT layout parameters in place of any it
        // had, and a plain View measured WRAP_CONTENT takes all the height
        // offered: the input method then covered the whole display, and
        // apps shrank to nothing or panned off the top (October 6, WhatsApp's
        // phone number screen).
        return new View(this) {
            @Override
            protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
                setMeasuredDimension(MeasureSpec.getSize(widthMeasureSpec), px);
            }
        };
    }

    /** Shown with a hardware keyboard too: Waydroid's keyboard is one. */
    @Override
    public boolean onEvaluateInputViewShown() {
        super.onEvaluateInputViewShown();
        return true;
    }

    @Override
    public boolean onEvaluateFullscreenMode() {
        return false;
    }

    private EditorInfo editor;

    @Override
    public void onStartInput(EditorInfo attribute, boolean restarting) {
        super.onStartInput(attribute, restarting);
        editor = attribute;
        reportField();
    }

    @Override
    public void onFinishInput() {
        super.onFinishInput();
        editor = null;
        Log.i(TAG, "field {\"on\":false}");
    }

    @Override
    public void onUpdateSelection(int oldSelStart, int oldSelEnd, int newSelStart, int newSelEnd,
                                  int candidatesStart, int candidatesEnd) {
        super.onUpdateSelection(oldSelStart, oldSelEnd, newSelStart, newSelEnd, candidatesStart, candidatesEnd);
        reportField();
    }

    /** text-input-v3's purposes: normal 0, number 3, phone 4, url 5, email 6,
     *  name 7, password 8, datetime 12, terminal 13 (raw keys). */
    private static int purpose(int type) {
        switch (type & InputType.TYPE_MASK_CLASS) {
        case InputType.TYPE_CLASS_NUMBER: return 3;
        case InputType.TYPE_CLASS_PHONE: return 4;
        case InputType.TYPE_CLASS_DATETIME: return 12;
        case InputType.TYPE_CLASS_TEXT: break;
        default: return 13;
        }
        switch (type & InputType.TYPE_MASK_VARIATION) {
        case InputType.TYPE_TEXT_VARIATION_URI: return 5;
        case InputType.TYPE_TEXT_VARIATION_EMAIL_ADDRESS:
        case InputType.TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS: return 6;
        case InputType.TYPE_TEXT_VARIATION_PERSON_NAME: return 7;
        case InputType.TYPE_TEXT_VARIATION_PASSWORD:
        case InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD:
        case InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD: return 8;
        default: return 0;
        }
    }

    private void reportField() {
        EditorInfo e = editor;
        if (e == null)
            return;
        int type = e.inputType;
        int purpose = purpose(type);
        // Hints in text-input-v3's bits: capitals wanted 4, each word 32,
        // sensitive 128.
        int hint = 0;
        if ((type & (InputType.TYPE_TEXT_FLAG_CAP_SENTENCES | InputType.TYPE_TEXT_FLAG_CAP_WORDS
                     | InputType.TYPE_TEXT_FLAG_CAP_CHARACTERS)) != 0)
            hint |= 4;
        if ((type & InputType.TYPE_TEXT_FLAG_CAP_WORDS) != 0)
            hint |= 32;
        if (purpose == 8)
            hint |= 128;
        CharSequence before = null;
        int caps = 0;
        InputConnection ic = getCurrentInputConnection();
        if (ic != null && purpose != 8) {
            before = ic.getTextBeforeCursor(64, 0);
            caps = ic.getCursorCapsMode(type);
        }
        try {
            JSONObject field = new JSONObject();
            field.put("on", true);
            field.put("purpose", purpose);
            field.put("hint", hint);
            field.put("before", before == null ? JSONObject.NULL : before.toString());
            field.put("caps", caps != 0);
            field.put("nocorrect", (type & InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS) != 0);
            Log.i(TAG, "field " + field);
        } catch (JSONException ignored) {
        }
    }

    @Override
    public void onWindowShown() {
        super.onWindowShown();
        Log.i(TAG, "shown");
    }

    @Override
    public void onWindowHidden() {
        super.onWindowHidden();
        Log.i(TAG, "hidden");
    }

    @Override
    public void onDestroy() {
        Log.i(TAG, "hidden");
        if (instance == this)
            instance = null;
        super.onDestroy();
    }
}
