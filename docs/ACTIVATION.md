# Licence activation: what the plug-in expects from the store

The AnyMeans store is the `anymeans-store` Cloudflare Worker at `https://anymeans-store.selfiat-marketing.workers.dev`. Its existing `/api/activate` and `/api/deactivate` contracts stay as they are. This page adds one thing: a **signed licence** in the activate reply, which the plug-in checks offline every time it loads.

The `activationToken` the store returns today is an HMAC. Only the server can check an HMAC, so the plug-in cannot tell a real token from a made-up one. A signature fixes that: the store signs with a private key it keeps secret, and the plug-in checks with the matching public key built into it.

## The change on the store (made by the store's maintainer)

1. **Generate an Ed25519 key pair once.**
   - The private key is kept as a Worker secret, e.g. `LICENSE_SIGNING_KEY` (PKCS#8, base64).
   - The **public key goes into the activation spec as 32 raw bytes, base64**. The plug-in builds it in.
2. **Every successful activate reply gets two more fields,** both on a first activation and when the same machine activates again (`alreadyActive: true`):

   ```json
   {
     "ok": true,
     "activationToken": "…unchanged…",
     "license": "<base64url of the payload bytes, no padding>",
     "signature": "<base64url of the Ed25519 signature over those payload bytes, no padding>",
     "activationsUsed": 1, "maxActivations": 1, "alreadyActive": false
   }
   ```

3. **The payload** is the UTF-8 bytes of this JSON object. The plug-in parses it after checking the signature, so key order and whitespace do not matter, as long as the signature is over exactly the bytes sent:

   ```json
   { "v": 1, "key": "<normalised key, 20 characters, no dashes>", "machineId": "<exactly as the plug-in sent it>",
     "productId": "<the record's productId>", "issuedAt": "<ISO 8601 time>" }
   ```

4. **Signing** in the Worker uses WebCrypto: `crypto.subtle.sign("Ed25519", privateKey, payloadBytes)`. This is standard RFC 8032 Ed25519, with SHA-512.

Nothing else on the store needs to change. Deactivate stays `POST {key, machineId}` and returns 200, or 403 with `code: "not_active_here"` when that machine no longer holds the key.

## What the plug-in does with it

- **On a 200 reply**, it checks the signature with the built-in public key. It then checks three fields:
  - `key` equals the normalised key that was typed;
  - `machineId` equals this computer's ID;
  - `productId` equals this plug-in's product ID.

  Only then does it store `license` and `signature`, in a per-user settings file (never in DAW projects).
- **At every load**, it repeats the same checks offline, with no network. If they fail, it shows the key panel again; it never locks the user out for good.
- **The machine ID** is `SHA-256("AnyMeans:" + juce::SystemStats::getUniqueDeviceID())` in hex. On macOS that device ID comes from the IOPlatformUUID. The raw ID is never sent or stored.
- **The key** is normalised before it is sent: upper case, spaces and dashes removed, and the Crockford look-alikes O → 0, I and L → 1. The store's own normalisation already accepts the result.

## Test key

Crème's test key (product `prod_Ve87zT8mss1owN`) is given to the owner directly; it is not kept in this public repository. Its licence record has to be added to the Worker's `LICENSES` KV namespace, with the KV key being the 20-character key and the value being the record JSON.
