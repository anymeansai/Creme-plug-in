#pragma once

#include <juce_data_structures/juce_data_structures.h>

// The per-user settings file (Creme.settings): the look and the window size (ui::Preferences) and the
// update check (update::UpdateChecker). Both read and write it on the message thread, each through a
// juce::PropertiesFile of its own that reloads the file before every change, so that neither loses
// what the other (or another process) has stored.

namespace creme::settings
{

/** The name of the lock that every process takes around reading or writing the file. */
inline constexpr const char* lockName = "com.anymeans.creme.settings";

/** Where the file is (~/Library/Application Support/Anymeans/Creme.settings on a Mac, %APPDATA%\Anymeans
    on Windows, ~/.config/Anymeans on Linux) and how it is stored. The caller adds the process lock.
*/
inline juce::PropertiesFile::Options fileOptions()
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
    return options;
}

inline juce::File file()
{
    return fileOptions().getDefaultFile();
}

} // namespace creme::settings
