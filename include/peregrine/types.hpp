 /*
 * =========================================================================
 *     ____                              _             __ __ 
 *    /  __\___  ________  ____ ________(_)_  _____   / // / 
 *   / /_/ / -_)/ __/ -_)/ _ `/__ / / / / _ \/ -_) / // /_ 
 *  / .___/\__//_/  \__/\_, /_/  /_/_/_/_//_/\__/ /__  __/ 
 * /_/                 /___/                        /_/    
 *
 *  Peregrine++ Web Application Framework
 *  Author: Harshad M. Kanani
 *  Copyright (c) 2026 Harshad Kanani. All rights reserved.
 *  SPDX-License-Identifier: Apache-2.0
 * =========================================================================
 */

 // ============================================================================
// peregrine/types.hpp
//
// Core server types, protocol options, file upload structures, and MIME type helpers.
// Part of the Peregrine C++ Web Framework.
// ============================================================================
#pragma once

#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "common.hpp"

namespace peregrine {

// ============================================================================
// Server Protocols & Configuration
// ============================================================================

// Forward declaration of OpenSSL EVP_PKEY
typedef struct evp_pkey_st EVP_PKEY;

enum class Protocol { HTTP, HTTPS };

struct ServerConfig {
    Protocol protocol = Protocol::HTTP;
    std::string host = "0.0.0.0";
    int port = 5000;
    int backlog = 128;

    // SSL / TLS configuration (required for HTTPS)
    std::string cert_file;
    std::string key_file;
    std::string tls_version = "TLS_1_2"; // "TLS_1_2" or "TLS_1_3"

    // Optional hardware or in-memory private key (e.g. ATECC hardware secure element)
    EVP_PKEY* hardware_private_key = nullptr;

    // Advanced SSL / TLS Cipher & Curve Configuration
    std::string ssl_cipher_list;     // TLS <= 1.2 ciphers (e.g., "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384")
    std::string ssl_ciphersuites;    // TLS 1.3 ciphersuites (e.g., "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256")
    std::string ssl_groups_list;     // Elliptic curve groups / curves list (e.g., "P-256")
    long ssl_options_flags = 0;      // Additional custom SSL_CTX options bitmask

    // Convenience method to configure hardened ECDSA + P-256 cipher profile
    void configure_ecdsa_p256_ciphers() {
        ssl_groups_list = "P-256";
        ssl_cipher_list = "ECDHE-ECDSA-AES128-GCM-SHA256:"
                          "ECDHE-ECDSA-AES256-GCM-SHA384";
        ssl_ciphersuites = "TLS_AES_128_GCM_SHA256:"
                           "TLS_AES_256_GCM_SHA384:"
                           "TLS_CHACHA20_POLY1305_SHA256";
    }

    // Concurrency / performance options
    size_t max_body_size = 64 * 1024 * 1024;  // 64 MB default for firmware and media packages
    size_t thread_pool_size = 8;              // 8 worker threads default
    size_t max_queue_size = 64;               // Maximum queued pending requests
    int socket_timeout_seconds = 10;          // Socket read/write timeout in seconds

    // File upload spooling options (Flask/Werkzeug-style hybrid buffering)
    size_t max_file_memory_size = 512 * 1024;  // 512 KB threshold for RAM vs disk spooling
    bool spool_files_to_disk = false;         // If true, file payloads > max_file_memory_size spool to temp files
    std::string upload_temp_dir;              // Directory for temporary upload files (empty = system default)
};

// ============================================================================
// File Upload Structure (multipart/form-data)
// ============================================================================

struct UploadedFile {
    std::string field_name;
    std::string filename;
    std::string content_type;
    std::string data;
    std::string temp_file_path; // Path to spooled temporary file if stored on disk

    bool is_in_memory() const {
        return temp_file_path.empty();
    }

    // Saves the uploaded file content to disk
    bool save(const std::string& path) const {
        if (!temp_file_path.empty()) {
            std::ifstream src(temp_file_path, std::ios::binary);
            if (!src) return false;
            std::ofstream dst(path, std::ios::binary);
            if (!dst) return false;

            char buffer[65536];
            while (src.read(buffer, sizeof(buffer)) || src.gcount() > 0) {
                dst.write(buffer, src.gcount());
            }
            return dst.good();
        }

        std::ofstream out(path, std::ios::binary);
        if (!out) return false;
        if (!data.empty()) {
            out.write(data.data(), static_cast<std::streamsize>(data.size()));
        }
        return out.good();
    }

    size_t size() const {
        if (!temp_file_path.empty()) {
            std::ifstream in(temp_file_path, std::ios::binary | std::ios::ate);
            if (in) {
                std::streampos pos = in.tellg();
                if (pos >= 0) {
                    return static_cast<size_t>(pos);
                }
            }
        }
        return data.size();
    }

    bool empty() const {
        return data.empty() && temp_file_path.empty() && filename.empty();
    }

    // Moves or transfers the file to the destination path.
    // Uses atomic rename on the same filesystem, or fast chunked copy.
    bool move_to(const std::string& path) {
        if (!temp_file_path.empty()) {
            if (std::rename(temp_file_path.c_str(), path.c_str()) == 0) {
                temp_file_path.clear();
                return true;
            }
            if (save(path)) {
                std::remove(temp_file_path.c_str());
                temp_file_path.clear();
                return true;
            }
            return false;
        }
        return save(path);
    }

    // Opens an input stream for reading the file content (binary mode)
    std::unique_ptr<std::istream> open_stream() const {
        if (!temp_file_path.empty()) {
            return std::unique_ptr<std::istream>(new std::ifstream(temp_file_path, std::ios::binary));
        }
        return std::unique_ptr<std::istream>(new std::istringstream(data));
    }

    // Returns the file payload (reads from temp file if spooled)
    std::string get_data() const {
        if (!temp_file_path.empty()) {
            std::ifstream in(temp_file_path, std::ios::binary);
            if (!in) return "";
            std::ostringstream ss;
            ss << in.rdbuf();
            return ss.str();
        }
        return data;
    }
};

// ============================================================================
// MIME Types
// ============================================================================

inline std::string guess_mime_type(const std::string& path) {
    static const std::map<std::string, std::string> types = {
        {".html",  "text/html; charset=utf-8"},
        {".htm",   "text/html; charset=utf-8"},
        {".css",   "text/css; charset=utf-8"},
        {".js",    "application/javascript; charset=utf-8"},
        {".mjs",   "application/javascript; charset=utf-8"},
        {".json",  "application/json"},
        {".txt",   "text/plain; charset=utf-8"},
        {".csv",   "text/csv; charset=utf-8"},
        {".xml",   "application/xml"},
        {".png",   "image/png"},
        {".jpg",   "image/jpeg"},
        {".jpeg",  "image/jpeg"},
        {".gif",   "image/gif"},
        {".svg",   "image/svg+xml"},
        {".ico",   "image/x-icon"},
        {".webp",  "image/webp"},
        {".pdf",   "application/pdf"},
        {".woff",  "font/woff"},
        {".woff2", "font/woff2"},
        {".ttf",   "font/ttf"},
        {".otf",   "font/otf"},
        {".mp4",   "video/mp4"},
        {".webm",  "video/webm"},
        {".mp3",   "audio/mpeg"},
        {".wav",   "audio/wav"},
        {".ogg",   "audio/ogg"},
        {".wasm",  "application/wasm"},
        {".zip",   "application/zip"},
        {".tar",   "application/x-tar"},
        {".gz",    "application/gzip"}
    };

    auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return "application/octet-stream";
    std::string ext = to_lower(path.substr(dot));
    auto it = types.find(ext);
    return (it != types.end()) ? it->second : "application/octet-stream";
}

}  // namespace peregrine
