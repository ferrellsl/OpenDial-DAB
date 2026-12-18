// Small helpers shared by the Linux app (POSIX versions of windows/src/util.*; paths are UTF-8).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

std::string fmt(const char *format, ...);            // printf into a std::string

std::string exeDir();                                 // folder of the opendial-dab program
std::string dataDir();                                // read-only data (fonts, licenses)
std::string configDir();                              // ~/.config/opendial-dab (settings, favorites)
std::string stateDir();                               // ~/.local/share/opendial-dab (slides, log)
void makeDirs(const std::string &path);

bool fileExists(const std::string &path);
bool readFile(const std::string &path, std::string &out);
bool writeFile(const std::string &path, const std::string &data);

std::vector<std::string> split(const std::string &s, char sep);
std::string trim(const std::string &s);
std::string upper(std::string s);
bool startsWith(const std::string &s, const std::string &p);
bool endsWith(const std::string &s, const std::string &p);

long long nowMs();                                    // monotonic
long long wallMs();                                   // Unix time in ms (UTC)
