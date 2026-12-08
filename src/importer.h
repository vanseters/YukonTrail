// Imports the game files from the user's CD image (.iso, or .cue/.bin).
#pragma once
#include <functional>
#include <string>

bool importCD(const std::string& imagePath, const std::string& dataDir, std::function<void(float)> progress,
              std::string& error);
bool cdImported(const std::string& dataDir);
void prepareDrives(const std::string& dataDir);  // creates INI files etc.
