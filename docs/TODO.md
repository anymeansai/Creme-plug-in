# To do

## Next session

1. **Clickable zone labels.** Clicking CREAM sets the range to 4–16 kHz, and clicking AIR sets it to 10–20 kHz. Each click is one host gesture covering both parameters, so the host can undo it in one step. The work is already specified in the workflow script `creme-clickable-zones` and scheduled for Monday 16 November, 10 pm MST.
2. **Licence activation.** The store is live at `https://store.anymeansaudio.com`, the one address for every store call (activate, deactivate and the update check), and allows one machine per key. See docs/ACTIVATION.md for its replies and the signed-licence format the plug-in verifies; its public key is in `src/licensing/LicenseConfig.h`. The plug-in side is built, behind the `CREME_REQUIRE_ACTIVATION` build switch (off by default); the lock is switched on with it.

## Licence activation (reviewed brief)

The user received the brief from another AI assistant and asked for it to be checked rather than taken at face value. It is listed below as it should be built, with corrections, followed by what is still open.

### What it does

- **No activation stored yet.**
  - The editor shows an activation panel inside the plug-in window, over the controls, in the same style as the how-to panel.
  - It does not open a separate window. Pop-up windows from a plug-in misbehave in hosts (focus, z-order, more than one instance), and they break pluginval.
  - The panel takes a key in the format `XXXXX-XXXXX-XXXXX-XXXXX`.
- **Key input.**
  - The key is **normalised** before it is sent: trim it, make it upper case, remove spaces, and accept it with or without dashes.
  - Sending the key "as typed" would make a pasted key with a trailing space fail.
  - The key is validated locally (format only) before anything is sent.
- **Machine ID.**
  - It comes from `juce::SystemStats::getUniqueDeviceID()`. JUCE 8 has it; on macOS it reads the IOPlatformUUID.
  - The value is hashed as `SHA-256("AnyMeans-Creme-v1:" + id)` with `juce::SHA256`. The salt stops the hash from matching other vendors' hashes of the same serial.
  - The raw ID is never sent or stored.
  - Do not use MAC addresses. They change with VPNs, docks and Wi-Fi.
- **Activate.**
  - `POST {SERVER_BASE_URL}/api/activate` with `{"key", "machineId", "productId"}`.
  - The URL must be HTTPS, with certificate checks left on and a timeout of 10–15 s.
  - The request runs on a background thread. It must never run on the audio thread, and must never block the message thread, or the DAW freezes.
  - The result is handed back to the editor with `MessageManager::callAsync` and a `SafePointer`, because the editor may have closed in the meantime.
- **Responses.**
  - **200 `{"ok": true, "activationToken": "…"}`:** store it as described under "Storage" and the plug-in is activated.
  - **200 with `ok` false, or JSON that cannot be read:** treat it as a server error (the original brief did not cover this).
  - **409:** show the server's error text, cut to a sane length. Add: "Deactivate it on the other computer, or contact support@anymeansaudio.com."
    - The rule is one machine per key. The store's 409 text today is "This key is already active on another machine. Deactivate it there first (or write to support@anymeansaudio.com)." It already names the support address, so it is shown as it is and the advice is added only to a text that does not.
  - **403:** show "That key isn't valid for this product."
  - **400, 404, 429, 5xx and anything else** (also missing from the original brief):
    - Show "Something went wrong (code N). Try again, or contact support@anymeansaudio.com."
    - For 429, add "Too many attempts; wait a minute."
  - **No connection or a timeout:** show "Couldn't reach the server — check your connection and try again."
  - The user can always retry, and is never locked out permanently.
- **Storage.**
  - Store the key and token in a per-user app-data file: `~/Library/Application Support/AnyMeans/Crème/activation`, through `juce::PropertiesFile`, the same way as the existing preferences.
  - Do **not** store them in the plug-in's saved state. Saved state travels inside DAW projects and would hand the licence to anyone who opens the project.
  - Write the file atomically, with an `InterProcessLock`, because several instances in several hosts can run at once.
  - When one instance activates, every open instance should notice and close its panel.
- **Offline after activation.**
  - After activation, never ask again on that machine. The only network call left is the daily update check (`GET /api/version`), which can be turned off in the gear menu.
- **Deactivate** (in the gear menu, as "Deactivate this computer…", with a confirmation step).
  - `POST {SERVER_BASE_URL}/api/deactivate` with `{"key", "machineId"}`. Add `"activationToken"` so the server can check that this machine really held the seat.
  - Delete the local token **only after the server confirms with 200**. The original brief deleted it regardless. If the request is offline or fails, the seat would stay used on the server while the plug-in forgot it, and the user could not move to a new computer.
  - On failure, show the error and keep the plug-in activated.
- **Constants.**
  - `SERVER_BASE_URL` and `PRODUCT_ID` go in one header, `src/licensing/LicenseConfig.h`, so they can be swapped at launch.
    - Done: `serverBaseUrl` is `https://store.anymeansaudio.com` and `productId` is `prod_Ve87zT8mss1owN`.
  - The support e-mail goes in the same header.

### Correction the brief missed: the token must be checked

As written, "save the token and never ask again" means **any** file with **any** token unlocks the plug-in, and it can be copied from machine to machine.

- **Fix:** the server signs the token over `{key, machineId, productId}` with a private key. The plug-in carries only the public key and checks two things at every load, offline:
  - the signature;
  - that the `machineId` in the token is this machine's.
- **How it is signed:**
  - `juce_cryptography` has `RSAKey`. JUCE's own `juce_product_unlocking` module (`OnlineUnlockStatus`, key files tied to machine IDs) already does this.
  - Either use that module, with the server producing its key-file format, or sign with RSA in the format above.
- **What the server needs:** whoever builds the server must use the matching signing scheme.
- **What is out of reach:** no scheme stops a determined cracker who patches the binary. This only stops casual copying.

### Must keep working

- pluginval at strictness 10, CI, the tests and the snapshot tool must all run **unactivated**. They make no network calls and open no blocking dialogs.
- Unactivated audio must behave the way decided below.

### Decided (user, 16 November)

1. **Before activation the plug-in does not work.** It passes the audio through untouched and shows the key panel. There is no trial. ("Eventually all of the plugins will need to have an activation key to work.")
2. **Not yet.** The plug-in is still in testing, so activation stays out of the builds for now. When it is built, it goes behind one build switch so test builds can run without a key.
3. **The server does not exist yet.** It has to be built before the plug-in side can be finished, because the address, the replies and the token signing must match. One server should serve every AnyMeans plug-in, told apart by `productId`. (Since built: the store at `https://store.anymeansaudio.com`.)
4. **Support address:** `support@anymeansaudio.com` is correct.
5. **No refunds on digital downloads**, so licences never need revoking and running fully offline after activation is fine.

### Still to do before launch

- ~~**Build the activation server**~~ (activate, deactivate, signed tokens, a way to issue keys when someone buys). Done: live at `https://store.anymeansaudio.com`, one machine per key.
- **Privacy.** Add a line to the README and the activation panel saying what is sent: the key, an anonymous hashed machine ID and the product ID.
- **JUCE licence for selling.** Under JUCE 8's Starter licence there is a revenue cap. Above it, a paid JUCE licence is needed. Check the current terms on juce.com before launch.
- ~~**VST3 licence from Steinberg.**~~ Nothing to sign. From VST3 SDK 3.8.0 the SDK is under the MIT License and Steinberg has withdrawn its proprietary licence (and the GPLv3 option). Crème is built with JUCE 8.0.18, whose bundled SDK is 3.8.0; JUCE must stay at 8.0.11 or later, the first with SDK 3.8.0. The MIT notice is in THIRD_PARTY_NOTICES.md, which every download carries.
