// Small helpers shared by the Windows app.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

std::wstring widen(const std::string &utf8);
std::string narrow(const std::wstring &w);
std::string fmt(const char *format, ...);            // printf into a std::string

std::wstring exeDir();                                // folder of OpenDial-DAB.exe
std::wstring dataDir();                               // read-only data next to the exe (data folder)
std::wstring roamingDir();                            // %APPDATA%\OpenDial-DAB (settings, favorites)
std::wstring localDir();                              // %LOCALAPPDATA%\OpenDial-DAB (slides, log)
void makeDirs(const std::wstring &path);

bool readFile(const std::wstring &path, std::string &out);
bool writeFile(const std::wstring &path, const std::string &data);
std::vector<std::wstring> listFiles(const std::wstring &dir);   // names only, files only
std::vector<std::wstring> listDirs(const std::wstring &dir);

std::vector<std::string> split(const std::string &s, char sep);
std::string trim(const std::string &s);
std::string upper(std::string s);
bool startsWith(const std::string &s, const std::string &p);
bool endsWith(const std::string &s, const std::string &p);

long long nowMs();                                    // monotonic (GetTickCount64)
long long wallMs();                                   // Unix time in ms (UTC)
