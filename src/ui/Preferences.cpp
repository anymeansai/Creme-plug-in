#include "Preferences.h"

#include <cmath>

namespace creme::ui
{
namespace
{
    constexpr const char* themeKey = "theme";
    constexpr const char* scaleKey = "windowScale";

    constexpr const char* themeNames[numThemes] = { "brulee", "whipped", "espresso" };

    juce::PropertiesFile::Options fileOptions (juce::InterProcessLock& lock)
    {
        juce::PropertiesFile::Options options;
        options.applicationName = "Creme";
        options.filenameSuffix = ".settings";
       #if JUCE_LINUX || JUCE_BSD
        options.folderName = ".config/Anymeans";
       #else
        options.folderName = "Anymeans";
       #endif
        options.osxLibrarySubFolder = "Application Support";
        options.commonToAllUsers = false;
        options.ignoreCaseOfKeyNames = false;
        options.doNotSave = false;
        options.millisecondsBeforeSaving = -1;   // written explicitly, straight after each change
        options.storageFormat = juce::PropertiesFile::storeAsXML;
        options.processLock = &lock;             // several hosts may run the plug-in at once
        return options;
    }

    float sanitiseScale (double scale) noexcept
    {
        if (! std::isfinite (scale))
            return 1.0f;

        // Kept to three decimals, which is how it is stored.
        const auto rounded = static_cast<float> (std::round (scale * 1000.0) / 1000.0);
        return juce::jlimit (Preferences::minWindowScale, Preferences::maxWindowScale, rounded);
    }
}

Preferences::Preferences()
    : fileLock ("com.anymeans.creme.settings")
{
    JUCE_ASSERT_MESSAGE_THREAD

    file = std::make_unique<juce::PropertiesFile> (fileOptions (fileLock));
    read();
}

Preferences::~Preferences()
{
    JUCE_ASSERT_MESSAGE_THREAD
}

void Preferences::read()
{
    const auto storedTheme = file->getValue (themeKey);

    for (int i = 0; i < numThemes; ++i)
        if (storedTheme == themeNames[i])
            theme = static_cast<ThemeId> (i);

    windowScale = sanitiseScale (file->getDoubleValue (scaleKey, 1.0));
}

void Preferences::write()
{
    // Pick up whatever another process has stored since, then lay our values on top.
    file->reload();
    file->setValue (themeKey, juce::String (themeNames[juce::jlimit (0, numThemes - 1, static_cast<int> (theme))]));
    file->setValue (scaleKey, juce::String (windowScale, 3));
    file->saveIfNeeded();   // failure (a read-only profile, say) just means the choice lasts for this session
}

void Preferences::setTheme (ThemeId newTheme)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (newTheme == theme)
        return;

    theme = newTheme;
    write();
    listeners.call ([newTheme] (Listener& l) { l.themePreferenceChanged (newTheme); });
}

void Preferences::setWindowScale (float newScale, bool notifyListeners)
{
    JUCE_ASSERT_MESSAGE_THREAD

    const auto scale = sanitiseScale (newScale);

    if (std::abs (scale - windowScale) > 1.0e-4f)
    {
        windowScale = scale;
        write();
    }

    // Always passed on: a window that was resized by hand may need to snap back to the stored size.
    if (notifyListeners)
        listeners.call ([scale] (Listener& l) { l.windowScalePreferenceChanged (scale); });
}

void Preferences::addListener (Listener* listener)        { listeners.add (listener); }
void Preferences::removeListener (Listener* listener)     { listeners.remove (listener); }

} // namespace creme::ui
