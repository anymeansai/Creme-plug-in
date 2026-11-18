# Licence activation: what the plug-in expects from the store

The store is the `anymeans-store` Cloudflare Worker at `https://anymeans-store.selfiat-marketing.workers.dev`. Its maintainer added a **signed licence** to the activate reply. The plug-in checks it offline every time it loads.

## The store's replies

- **`POST /api/activate` with `{"key", "machineId", "productId"}`.**
  - **200, a new activation or the same machine again:**

    ```json
    { "ok": true, "activationToken": "<64 hex, an HMAC only the server can check: stored, not trusted>",
      "license": { "payload": "anymeans-license-v1|<KEY>|<machineId>|<productId>",
                   "signature": "<standard base64, with padding, of the 64-byte Ed25519 signature over the payload's UTF-8 bytes>",
                   "alg": "Ed25519" },
      "activationsUsed": 1, "maxActivations": 1, "alreadyActive": false }
    ```

    `license` is `null` if the store has no signing key set. **The plug-in treats that as not activated.**
  - **409:** `code: "activation_limit"`.
  - **403:** `code` is one of `invalid_key`, `unknown_key` or `wrong_product`.
  - **400:** `code: "bad_request"`.

  Every failure carries `{ "ok": false, "code", "error" }`, where `error` is text that can be shown to the user.
- **`POST /api/deactivate` with `{"key", "machineId"}`.** It returns 200, or 403. A 403 with `code: "not_active_here"` means this machine no longer holds the key.

## What the plug-in checks

- **The payload it signs** is rebuilt on every launch from what the plug-in already has. The stored payload is not trusted:
  `"anymeans-license-v1|" + KEY + "|" + MACHINE_ID + "|" + PRODUCT_ID`
  - `KEY` is the stored key, normalised: upper case, every character outside 0–9 and A–Z removed. The plug-in also maps O → 0, and I and L → 1, before it sends the key, and stores the key exactly as sent.
  - `MACHINE_ID` is this computer's ID: `SHA-256("AnyMeans:" + juce::SystemStats::getUniqueDeviceID())` as lower-case hex.
  - `PRODUCT_ID` is Crème's ID, `prod_Ve87zT8mss1owN`.
- **The public key** is Ed25519, raw 32 bytes, hex `7acdbd078095b8d36a9c91dfaa2166c820fbb382bc71d8659bfd1153231e2307`.
- **The plug-in is activated only if the signature verifies** against the rebuilt payload.
- **What is stored**, in the per-user settings, never in DAW projects: the key, the token, the payload and the signature. Deactivating deletes all four, but only after the store confirms (200, or 403 `not_active_here`).

## Test key

Crème's test key is given to the owner directly; it is not kept in this public repository. Its licence record has to be added to the Worker's `LICENSES` KV namespace before it works.
