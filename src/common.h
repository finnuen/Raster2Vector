// Small shared helpers: paths, logging, file access, formatting.
// Everything the app writes lives under %LOCALAPPDATA%\Raster2Vector, because
// model files are hundreds of megabytes and must not roam.
#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace r2v {

std::wstring widen(const std::string & s);
std::string  narrow(const std::wstring & s);

std::string app_dir();      // %LOCALAPPDATA%\Raster2Vector
std::string models_dir();   // ...\models
std::string ui_dir();       // ...\ui\<version>
std::string log_path();     // ...\raster2vector.log

void logf(const char * fmt, ...);

void ensure_dir(const std::string & path);
bool file_exists(const std::string & path);
uint64_t file_size(const std::string & path);
bool read_file(const std::string & path, std::string & out);
bool write_file(const std::string & path, const std::string & data);
bool remove_file(const std::string & path);           // moves to the recycle bin
bool rename_file(const std::string & from, const std::string & to);
std::vector<std::string> list_gguf(const std::string & dir);

std::string format_bytes(uint64_t n);
std::string format_gb(uint64_t bytes);                // "3.8 GB"
std::string lower(std::string s);
std::string base_name(const std::string & path);
std::string dir_name(const std::string & path);
std::string base64_encode(const std::string & data);
bool        base64_decode(const std::string & text, std::string & out);
uint64_t    now_ms();

// Physical cores, not logical: llama.cpp spins its own threads, and handing it
// one per hyper-thread makes it slower, not faster.
int physical_cores();

} // namespace r2v
