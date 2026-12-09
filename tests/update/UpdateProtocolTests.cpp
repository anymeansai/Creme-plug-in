// The update check's pieces on their own: comparing versions, reading the store's reply (good,
// "latestVersion": null, "ok": false, wrong types, missing fields, garbage, a huge body), and which
// links may be opened.

#include "UpdateSupport.h"

#include <utility>

using namespace updatetest;

namespace
{
    Answer interpret (const juce::String& body, Platform platform = Platform::windows)
    {
        return interpretVersionReply (replyWith (200, body), platform);
    }

    bool fails (const juce::String& body)
    {
        return interpret (body).kind == Answer::Kind::failed;
    }

    /** A good reply with one field given as this JSON instead (or left out, if it is empty). */
    juce::String replyWithField (const char* name, const juce::String& json)
    {
        const std::pair<const char*, const char*> fields[] =
        {
            { "ok", "true" },
            { "product", "\"Cr\\u00e8me\"" },
            { "latestVersion", "\"2.0.0\"" },
            { "downloadUrl", "\"https://d.example.com/w.exe\"" },
            { "downloadUrlMac", "\"https://d.example.com/m.pkg\"" },
            { "notesUrl", "\"https://anymeansaudio.com/creme\"" },
            { "message", "null" }
        };

        juce::StringArray parts;

        for (const auto& [field, value] : fields)
        {
            const auto text = juce::String (field) == name ? json : juce::String (value);

            if (text.isNotEmpty())
                parts.add ("\"" + juce::String (field) + "\": " + text);
        }

        return "{" + parts.joinIntoString (", ") + "}";
    }
}

//==============================================================================
CREME_TEST (updateVersionsCompareAsNumbers)
{
    CHECK (isNewer ("0.10.2", "0.9.9"));
    CHECK (! isNewer ("0.9.9", "0.10.2"));
    CHECK (isNewer ("0.10.2", "0.10.1"));
    CHECK (isNewer ("1.0.0", "0.99.99"));
    CHECK (isNewer ("2.0", "1.9.9"));
    CHECK (isNewer ("1.2.1", "1.2"));           // a missing patch is 0
    CHECK (! isNewer ("1.2", "1.2.0"));
    CHECK (! isNewer ("1.2.0", "1.2"));
    CHECK (! isNewer ("0.1.0", "0.1.0"));
    CHECK (isNewer ("10.0.0", "9.0.0"));        // not compared as text
    CHECK (isNewer ("0.1.10", "0.1.9"));
    CHECK (isNewer (" 0.2.0 ", "0.1.0"));       // spaces around it are allowed

    const auto parsed = parseVersion ("12.34.56");
    CHECK (parsed.has_value() && parsed->majorPart == 12 && parsed->minorPart == 34 && parsed->patchPart == 56);
    CHECK (parseVersion ("007.1").has_value());

    CHECK (isSameRelease ("1.2", "1.2.0"));
    CHECK (isSameRelease ("0.10.2", "0.10.2"));
    CHECK (! isSameRelease ("0.10.2", "0.10.3"));
    CHECK (! isSameRelease ("garbage", "1.0.0"));
}

CREME_TEST (updateUnparsableVersionsAreNeverNewer)
{
    for (const auto* text : { "", " ", "1", "1.", ".1", "1..2", "1.2.", "1.2.3.4", "v1.2.3", "V1.2", "1.2.3-beta",
                              "1.2.3+build", "1.2.x", "1,2,3", "1. 2.3", "-1.2.3", "1.-2.3", "1234567.0.0", "0.0.9999999",
                              "1e3.0.0", "0x10.0.0", "null", "latest" })
    {
        CHECK_MSG (! parseVersion (text).has_value(), "\"" << text << "\" taken as a version");
        CHECK_MSG (! isNewer (text, "0.0.1"), "\"" << text << "\" is newer");
        CHECK_MSG (! isNewer ("99.0.0", text), "newer than \"" << text << "\"");
    }

    // Digits that are not ASCII ones (full-width) are not digits here.
    CHECK (! parseVersion (juce::String::fromUTF8 ("\xef\xbc\x91.\xef\xbc\x92.\xef\xbc\x93")).has_value());
    CHECK (parseVersion ("999999.999999.999999").has_value());
}

//==============================================================================
CREME_TEST (updateGoodReplyGivesTheReleaseForThisPlatform)
{
    const auto reply = storeReply ("0.10.2", "https://downloads.anymeansaudio.com/Creme-0.10.2-Windows.exe",
                                   "https://dl.anymeansaudio.com/Creme-0.10.2-macOS.pkg", "https://anymeansaudio.com/creme");

    const auto windows = interpretVersionReply (reply, Platform::windows);
    CHECK (windows.kind == Answer::Kind::release);
    CHECK (windows.release.version == "0.10.2");
    CHECK (windows.release.product == juce::String::fromUTF8 ("Cr\xc3\xa8me"));
    CHECK (windows.release.message.isEmpty());
    CHECK (windows.release.downloadUrl == "https://downloads.anymeansaudio.com/Creme-0.10.2-Windows.exe");
    CHECK (windows.release.notesUrl == "https://anymeansaudio.com/creme");
    CHECK (windows.release.getLink() == windows.release.downloadUrl);

    const auto mac = interpretVersionReply (reply, Platform::macOS);
    CHECK (mac.kind == Answer::Kind::release);
    CHECK (mac.release.downloadUrl == "https://dl.anymeansaudio.com/Creme-0.10.2-macOS.pkg");

    const auto linuxBuild = interpretVersionReply (reply, Platform::other);
    CHECK (linuxBuild.release.downloadUrl == windows.release.downloadUrl);

    // The store's example, word for word (another product's, but the same shape).
    const auto example = interpret (R"({
      "ok": true,
      "product": "ArtFreq",
      "latestVersion": "0.10.2",
      "downloadUrl": "https://downloads.anymeansaudio.com/ArtFreq-0.10.2-Windows.exe",
      "downloadUrlMac": "https://dl.anymeansaudio.com/ArtFreq-0.10.2-macOS.pkg",
      "notesUrl": "https://anymeansaudio.com/artfreq",
      "message": null
    })", Platform::macOS);

    CHECK (example.kind == Answer::Kind::release);
    CHECK (example.release.version == "0.10.2");
    CHECK (example.release.product == "ArtFreq");
    CHECK (example.release.downloadUrl == "https://dl.anymeansaudio.com/ArtFreq-0.10.2-macOS.pkg");

    // A message from the store is shown as it is (on one line); unknown fields are ignored.
    const auto withMessage = interpret (replyWithField ("message", "\"Cr\\u00e8me 2 is here:\\nnew Smooth.\"").replace ("{", "{\"extra\": [1, 2], "));
    CHECK (withMessage.kind == Answer::Kind::release);
    CHECK (withMessage.release.message == juce::String::fromUTF8 ("Cr\xc3\xa8me 2 is here: new Smooth."));
}

CREME_TEST (updateNullLatestVersionIsNoRelease)
{
    CHECK (interpretVersionReply (storeReply ("null")).kind == Answer::Kind::noRelease);
    CHECK (interpret (R"({"ok": true, "latestVersion": null})").kind == Answer::Kind::noRelease);

    // A version that cannot be compared is no release either: nothing to tell.
    CHECK (interpretVersionReply (storeReply ("2.0.0-beta")).kind == Answer::Kind::noRelease);
    CHECK (interpretVersionReply (storeReply ("soon")).kind == Answer::Kind::noRelease);
}

CREME_TEST (updateFailedRepliesAreIgnored)
{
    // Not reached, or not a 200.
    CHECK (interpretVersionReply (offline()).kind == Answer::Kind::failed);

    for (const auto status : { 0, 201, 204, 301, 302, 400, 403, 404, 429, 500, 503 })
    {
        auto reply = storeReply ("2.0.0");
        reply.status = status;
        CHECK_MSG (interpretVersionReply (reply).kind == Answer::Kind::failed, "status " << status);
    }

    // "ok" false, missing, or not the boolean true.
    CHECK (fails (R"({"ok": false, "code": "unknown_product", "error": "No such product."})"));
    CHECK (fails (R"({"ok": false, "latestVersion": "2.0.0"})"));
    CHECK (fails (replyWithField ("ok", "")));
    CHECK (fails (replyWithField ("ok", "\"true\"")));
    CHECK (fails (replyWithField ("ok", "1")));
    CHECK (fails (replyWithField ("ok", "null")));

    // "latestVersion" missing, or of the wrong type.
    CHECK (fails (replyWithField ("latestVersion", "")));
    CHECK (fails (replyWithField ("latestVersion", "2")));
    CHECK (fails (replyWithField ("latestVersion", "2.0")));
    CHECK (fails (replyWithField ("latestVersion", "true")));
    CHECK (fails (replyWithField ("latestVersion", "[\"2.0.0\"]")));
    CHECK (fails (replyWithField ("latestVersion", "{\"version\": \"2.0.0\"}")));

    // The other fields may be missing or null, but not of another type.
    for (const auto* field : { "product", "message", "downloadUrl", "downloadUrlMac", "notesUrl" })
    {
        CHECK_MSG (! fails (replyWithField (field, "")), field << " missing");
        CHECK_MSG (! fails (replyWithField (field, "null")), field << " null");

        for (const auto* wrong : { "1", "true", "[]", "{}", "[\"https://x.example.com\"]" })
            CHECK_MSG (fails (replyWithField (field, wrong)), field << ": " << wrong);
    }

    // Not JSON, or not an object.
    for (const auto* garbage : { "", " ", "null", "true", "\"2.0.0\"", "[]", "[{\"ok\": true, \"latestVersion\": \"2.0.0\"}]", "{",
                                 "{\"ok\": true, \"latestVersion\": \"2.0.0\"", "<html><body>502 Bad Gateway</body></html>",
                                 "ok=true&latestVersion=2.0.0" })
        CHECK_MSG (fails (garbage), "accepted: " << garbage);

    CHECK (fails (juce::String::fromUTF8 ("\xef\xbb\xbf")));

    // A good object with something after it is not JSON either (juce::JSON would stop at the brace).
    const juce::String good (R"({"ok": true, "latestVersion": "2.0.0"})");
    CHECK (! fails (good + " \r\n\t"));
    CHECK (fails (good + "<html>502</html>"));
    CHECK (fails (good + good));
    CHECK (fails (good + "]"));
    CHECK (fails (good + " x"));

    CHECK (fails (juce::String::repeatedString ("\x01\x02", 500)));
}

CREME_TEST (updateMissingFieldsLeaveTheReleaseWithoutThem)
{
    const auto bare = interpret (R"({"ok": true, "latestVersion": "2.0.0"})");
    CHECK (bare.kind == Answer::Kind::release);
    CHECK (bare.release.version == "2.0.0");
    CHECK (bare.release.product.isEmpty());
    CHECK (bare.release.message.isEmpty());
    CHECK (bare.release.downloadUrl.isEmpty());
    CHECK (bare.release.notesUrl.isEmpty());
    CHECK (bare.release.getLink().isEmpty());

    // Without this platform's download, the release's page.
    const auto notesOnly = interpretVersionReply (storeReply ("2.0.0", "", "https://dl.example.com/m.pkg", "https://anymeansaudio.com/creme"),
                                                  Platform::windows);
    CHECK (notesOnly.release.downloadUrl.isEmpty());
    CHECK (notesOnly.release.getLink() == "https://anymeansaudio.com/creme");
}

CREME_TEST (updateHugeOrDeepRepliesAreRefused)
{
    // A huge body, even a well-formed one, is refused without being read as JSON.
    const auto padding = juce::String::repeatedString (" ", 2 * 1024 * 1024);
    CHECK (fails ("{\"ok\": true, \"latestVersion\": \"2.0.0\"," + padding + "\"message\": null}"));
    CHECK (fails (juce::String::repeatedString ("A", maximumReplyBytes + 1)));

    // Just under the limit is fine.
    const auto small = "{\"ok\": true, \"latestVersion\": \"2.0.0\", \"pad\": \""
                       + juce::String::repeatedString ("x", maximumReplyBytes - 100) + "\"}";
    CHECK (small.getNumBytesAsUTF8() <= static_cast<size_t> (maximumReplyBytes));
    CHECK (interpret (small).kind == Answer::Kind::release);

    // Brackets nested thousands deep are refused before the parser goes down into them.
    CHECK (fails (juce::String::repeatedString ("[", 10000)));
    CHECK (fails ("{\"ok\": true, \"latestVersion\": \"2.0.0\", \"x\": " + juce::String::repeatedString ("[", 5000)
                  + juce::String::repeatedString ("]", 5000) + "}"));

    // Brackets inside a string are just text.
    CHECK (interpret ("{\"ok\": true, \"latestVersion\": \"2.0.0\", \"message\": \"[[[[[[[[[[[[{{{{{{{{{\"}").kind == Answer::Kind::release);
}

CREME_TEST (updateServerTextIsMadeSafeToShow)
{
    // One line, single spaces, no control or invisible direction-changing characters.
    const auto messy = interpret (replyWithField ("message", "\"  Cr\\u00e8me\\t2.0\\r\\n\\u0007is \\u202eout\\u202c\\u200b now  \""));
    CHECK (messy.release.message == juce::String::fromUTF8 ("Cr\xc3\xa8me 2.0 is out now"));

    // A long message is cut at a word, with an ellipsis.
    const auto longText = juce::String::repeatedString ("word ", 100);
    const auto cut = interpret (replyWithField ("message", "\"" + longText + "\""));
    CHECK (cut.release.message.length() <= maximumMessageLength);
    CHECK (cut.release.message.endsWith (juce::String::fromUTF8 ("\xe2\x80\xa6")));
    CHECK (cut.release.message.startsWith ("word word"));

    const auto longProduct = interpret (replyWithField ("product", "\"" + juce::String::repeatedString ("Name", 30) + "\""));
    CHECK (longProduct.release.product.length() <= maximumProductLength);

    // An empty or blank message is no message.
    CHECK (interpret (replyWithField ("message", "\"   \"")).release.message.isEmpty());
}

//==============================================================================
CREME_TEST (updateOnlySafeHttpsLinksAreKept)
{
    for (const auto* good : { "https://anymeansaudio.com/creme", "https://dl.anymeansaudio.com/Creme-0.10.2-macOS.pkg",
                              "https://downloads.anymeansaudio.com/Creme%200.10.2.exe?x=1&y=2#top", "https://a.b",
                              "https://cdn.example.com:8443/file.zip", "https://x.example.com/(1)/~me/a+b,c;d=e!'*@:",
                              "https://d.example.com/a%2Fb%7e?q=%E2%80%A6#x" })
        CHECK_MSG (isSafeUrl (good), "refused: " << good);

    // Nothing a shell would expand: on Linux the link reaches the browser through /bin/sh, inside
    // double quotes, where "$(...)" and `...` run commands. Nor what macOS's NSURL may refuse.
    for (const auto* bad : { "https://x.example.com/$(reboot)", "https://x.example.com/$(rm$IFS-rf$IFS$HOME)",
                             "https://x.example.com/a$HOME", "https://x.example.com/`id`", "https://x.example.com/a[1]",
                             "https://x.example.com/a%", "https://x.example.com/a%2", "https://x.example.com/a%zz",
                             "https://x.example.com/a%%41", "https://x.example.com/a#b#c" })
        CHECK_MSG (! isSafeUrl (bad), "accepted: [" << bad << "]");

    for (const auto* bad : { "", "http://anymeansaudio.com/creme", "HTTPS://anymeansaudio.com/creme", "javascript:alert(1)",
                             "file:///etc/passwd", "ftp://example.com/x", "data:text/html,hi", "smb://server/share",
                             "//anymeansaudio.com/creme", "anymeansaudio.com/creme", "https://", "https:///path",
                             " https://anymeansaudio.com/creme", "https://anymeansaudio.com/creme ", "https://anymeansaudio.com/cr eme",
                             "https://anymeansaudio.com/\ncreme", "https://anymeansaudio.com/\tx", "https://anymeansaudio.com\\@evil.com",
                             "https://anymeansaudio.com\"onclick", "https://anymeansaudio.com/<script>", "https://user@evil.com/",
                             "https://anymeansaudio.com:pass@evil.com/", "https://localhost/x", "https://.example.com/",
                             "https://example.com./", "https://-example.com/", "https://exa..mple.com/", "https://example.com:/x",
                             "https://example.com:123456/x", "https://example.com:80a/x", "https://[::1]/x", "https://ex_ample.com/",
                             "https://example.com/{x}", "https://example.com/a|b", "https://example.com/a^b", "https://example.com/`" })
        CHECK_MSG (! isSafeUrl (bad), "accepted: [" << bad << "]");

    CHECK (! isSafeUrl (juce::String::fromUTF8 ("https://anymeans\xc3\xa4udio.com/")));     // not ASCII
    CHECK (! isSafeUrl (juce::String::fromUTF8 ("https://anymeansaudio.com/\xe2\x80\xae")));
    CHECK (! isSafeUrl (juce::String ("https://example.com/") + juce::String::charToString (0x7f)));

    // At most 2048 characters.
    const juce::String base ("https://example.com/");
    CHECK (isSafeUrl (base + juce::String::repeatedString ("a", maximumUrlLength - base.length())));
    CHECK (! isSafeUrl (base + juce::String::repeatedString ("a", maximumUrlLength - base.length() + 1)));
}

CREME_TEST (updateUnsafeLinksFallBackToTheReleasePageOrNothing)
{
    // This platform's download is not https: the release's page instead.
    const auto toPage = interpretVersionReply (storeReply ("2.0.0", "http://downloads.anymeansaudio.com/Creme.exe",
                                                           "https://dl.example.com/m.pkg", "https://anymeansaudio.com/creme"),
                                               Platform::windows);
    CHECK (toPage.kind == Answer::Kind::release);
    CHECK (toPage.release.downloadUrl.isEmpty());
    CHECK (toPage.release.getLink() == "https://anymeansaudio.com/creme");

    // Neither is: no link at all (and the notice has no Download button).
    const auto none = interpretVersionReply (storeReply ("2.0.0", "https://d.example.com/w.exe", "javascript:alert(1)",
                                                         "file:///Applications"),
                                             Platform::macOS);
    CHECK (none.kind == Answer::Kind::release);
    CHECK (none.release.getLink().isEmpty());

    // The request itself: the store's address and the product, nothing else.
    CHECK (versionRequestUrl ("https://anymeans-store.selfiat-marketing.workers.dev", "prod_Ve87zT8mss1owN")
           == "https://anymeans-store.selfiat-marketing.workers.dev/api/version?product=prod_Ve87zT8mss1owN");
}
