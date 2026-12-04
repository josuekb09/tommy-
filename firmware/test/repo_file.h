#pragma once

// Reads a file of the repository from a native test. PlatformIO runs the test
// program from the firmware/ folder; the other prefixes cover other runners.

#include <fstream>
#include <sstream>
#include <string>

inline std::string readRepoFile(const std::string& path) {
  const char* prefixes[] = {"../", "", "../../", "../../../", "../../../../"};
  for (const char* prefix : prefixes) {
    std::ifstream in(std::string(prefix) + path, std::ios::binary);
    if (in) {
      std::ostringstream text;
      text << in.rdbuf();
      return text.str();
    }
  }
  return "";
}
