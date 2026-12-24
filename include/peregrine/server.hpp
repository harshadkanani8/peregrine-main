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
// peregrine/server.hpp
//
// HTTP/1.1 parsing engine, multipart/form-data processor, TLS context setup,
// and response serializer.
// Part of the Peregrine C++ Web Framework.
// ============================================================================
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>
#ifdef _WIN32
#include <cstdlib>
#include <direct.h>
#define PEREGRINE_MKDIR(p) _mkdir(p)
#else
#include <unistd.h>
#define PEREGRINE_MKDIR(p) mkdir((p), 0755)
#endif

#include <openssl/err.h>
#include <openssl/ssl.h>

#include "common.hpp"
#include "connection.hpp"
#include "request.hpp"
#include "response.hpp"
#include "types.hpp"

namespace peregrine {
namespace detail {

inline SSL_CTX* create_ssl_context(const ServerConfig& config) {
    OpenSSL_add_all_algorithms();
    SSL_load_error_strings();
    const SSL_METHOD* method = TLS_server_method();
    SSL_CTX* ctx = SSL_CTX_new(method);
    if (!ctx) {
        std::cerr << "Error creating SSL context\n";
        return nullptr;
    }

    // Configure minimum TLS protocol version
    if (config.tls_version == "TLS_1_3") {
#ifdef TLS1_3_VERSION
        SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
#else
        SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
#endif
    } else {
#ifdef TLS1_2_VERSION
        SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
#else
        SSL_CTX_set_options(ctx, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_TLSv1 | SSL_OP_NO_TLSv1_1);
#endif
    }

    // Modern hardened SSL options (CRIME defense, renegotiation protection, server cipher preference)
    long ssl_opts = 0;
#ifdef SSL_OP_NO_COMPRESSION
    ssl_opts |= SSL_OP_NO_COMPRESSION;
#endif
#ifdef SSL_OP_NO_RENEGOTIATION
    ssl_opts |= SSL_OP_NO_RENEGOTIATION;
#endif
#ifdef SSL_OP_CIPHER_SERVER_PREFERENCE
    ssl_opts |= SSL_OP_CIPHER_SERVER_PREFERENCE;
#endif
#ifdef SSL_OP_SINGLE_ECDH_USE
    ssl_opts |= SSL_OP_SINGLE_ECDH_USE;
#endif
    ssl_opts |= config.ssl_options_flags;
    if (ssl_opts != 0) {
        SSL_CTX_set_options(ctx, ssl_opts);
    }

    // Supported Elliptic Curve Groups (e.g. "P-256")
    if (!config.ssl_groups_list.empty()) {
#if OPENSSL_VERSION_NUMBER >= 0x10101000L
        if (SSL_CTX_set1_groups_list(ctx, config.ssl_groups_list.c_str()) <= 0) {
            std::cerr << "Warning: Failed to set SSL groups list: " << config.ssl_groups_list << "\n";
            ERR_print_errors_fp(stderr);
        }
#elif OPENSSL_VERSION_NUMBER >= 0x10002000L
        if (SSL_CTX_set1_curves_list(ctx, config.ssl_groups_list.c_str()) <= 0) {
            std::cerr << "Warning: Failed to set SSL curves list: " << config.ssl_groups_list << "\n";
            ERR_print_errors_fp(stderr);
        }
#endif
    }

    // TLS <= 1.2 Cipher List (e.g. "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384")
    if (!config.ssl_cipher_list.empty()) {
        if (SSL_CTX_set_cipher_list(ctx, config.ssl_cipher_list.c_str()) <= 0) {
            std::cerr << "Warning: Failed to set SSL cipher list: " << config.ssl_cipher_list << "\n";
            ERR_print_errors_fp(stderr);
        }
    }

    // TLS 1.3 Ciphersuites (e.g. "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256")
    if (!config.ssl_ciphersuites.empty()) {
#if defined(TLS1_3_VERSION) || OPENSSL_VERSION_NUMBER >= 0x10101000L
        if (SSL_CTX_set_ciphersuites(ctx, config.ssl_ciphersuites.c_str()) <= 0) {
            std::cerr << "Warning: Failed to set TLS 1.3 ciphersuites: " << config.ssl_ciphersuites << "\n";
            ERR_print_errors_fp(stderr);
        }
#endif
    }

    if (SSL_CTX_use_certificate_file(ctx, config.cert_file.c_str(), SSL_FILETYPE_PEM) <= 0) {
        std::cerr << "Error loading certificate: " << config.cert_file << "\n";
        ERR_print_errors_fp(stderr);
        SSL_CTX_free(ctx);
        return nullptr;
    }

    if (config.hardware_private_key != nullptr) {
        if (SSL_CTX_use_PrivateKey(ctx, config.hardware_private_key) <= 0) {
            std::cerr << "Error attaching hardware private key\n";
            ERR_print_errors_fp(stderr);
            SSL_CTX_free(ctx);
            return nullptr;
        }
    } else if (!config.key_file.empty()) {
        if (SSL_CTX_use_PrivateKey_file(ctx, config.key_file.c_str(), SSL_FILETYPE_PEM) <= 0) {
            std::cerr << "Error loading private key: " << config.key_file << "\n";
            ERR_print_errors_fp(stderr);
            SSL_CTX_free(ctx);
            return nullptr;
        }
    } else {
        std::cerr << "Error: Neither hardware_private_key nor key_file was provided for HTTPS\n";
        SSL_CTX_free(ctx);
        return nullptr;
    }

    if (!SSL_CTX_check_private_key(ctx)) {
        std::cerr << "Private key does not match the certificate public key\n";
        SSL_CTX_free(ctx);
        return nullptr;
    }

    return ctx;
}

inline SSL_CTX* create_ssl_context(const std::string& cert_file,
                                  const std::string& key_file,
                                  const std::string& tls_version = "TLS_1_2") {
    ServerConfig cfg;
    cfg.cert_file = cert_file;
    cfg.key_file = key_file;
    cfg.tls_version = tls_version;
    return create_ssl_context(cfg);
}

inline SSL_CTX* create_ssl_context(const std::string& cert_file,
                                  EVP_PKEY* hardware_private_key,
                                  const std::string& tls_version = "TLS_1_2") {
    ServerConfig cfg;
    cfg.cert_file = cert_file;
    cfg.hardware_private_key = hardware_private_key;
    cfg.tls_version = tls_version;
    return create_ssl_context(cfg);
}

inline std::string get_upload_temp_dir(const std::string& configured_dir = "") {
    if (!configured_dir.empty()) {
        struct stat st;
        if (stat(configured_dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            return configured_dir;
        }
        PEREGRINE_MKDIR(configured_dir.c_str());
        if (stat(configured_dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            return configured_dir;
        }
    }
#ifdef _WIN32
    const char* win_tmp = std::getenv("TEMP");
    std::string base_tmp = (win_tmp && *win_tmp) ? std::string(win_tmp) : ".";
    std::string tdir = base_tmp + "/peregrine_uploads";
    struct stat st;
    PEREGRINE_MKDIR(tdir.c_str());
    if (stat(tdir.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        return tdir;
    }
    return base_tmp;
#else
    struct stat st;
    if (stat("/data", &st) == 0 && S_ISDIR(st.st_mode)) {
        std::string ddir = "/data/tmp_uploads";
        PEREGRINE_MKDIR(ddir.c_str());
        if (stat(ddir.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            return ddir;
        }
    }
    std::string tdir = "/tmp/peregrine_uploads";
    PEREGRINE_MKDIR(tdir.c_str());
    if (stat(tdir.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
        return tdir;
    }
    return "/tmp";
#endif
}

inline void parse_multipart(Request& req, const std::string& content_type_header) {
    auto bpos = content_type_header.find("boundary=");
    if (bpos == std::string::npos) return;
    std::string bval = trim(content_type_header.substr(bpos + 9));
    auto semi = bval.find(';');
    if (semi != std::string::npos) {
        bval = trim(bval.substr(0, semi));
    }
    if (bval.size() >= 2 && bval.front() == '"' && bval.back() == '"') {
        bval = bval.substr(1, bval.size() - 2);
    }
    std::string boundary = "--" + bval;

    size_t pos = 0;
    while ((pos = req.body.find(boundary, pos)) != std::string::npos) {
        pos += boundary.size();
        if (pos + 1 < req.body.size() && req.body[pos] == '-' && req.body[pos + 1] == '-') {
            break;  // End boundary
        }
        if (pos + 1 < req.body.size() && req.body[pos] == '\r' && req.body[pos + 1] == '\n') {
            pos += 2;
        }

        size_t next_boundary = req.body.find(boundary, pos);
        if (next_boundary == std::string::npos) break;

        std::string part = req.body.substr(pos, next_boundary - pos);
        if (part.size() >= 2 && part.substr(part.size() - 2) == "\r\n") {
            part.erase(part.size() - 2);
        }

        size_t header_end = part.find("\r\n\r\n");
        if (header_end == std::string::npos) continue;

        std::string part_headers = part.substr(0, header_end);
        std::string part_body = part.substr(header_end + 4);

        std::string name, filename, ctype;
        bool is_file = false;
        for (const auto& hline : split(part_headers, '\n')) {
            std::string h = trim(hline);
            std::string h_lower = to_lower(h);
            if (starts_with(h_lower, "content-disposition:")) {
                auto name_pos = h_lower.find("name=\"");
                if (name_pos != std::string::npos) {
                    auto name_end = h.find('"', name_pos + 6);
                    if (name_end != std::string::npos) {
                        name = h.substr(name_pos + 6, name_end - name_pos - 6);
                    }
                }
                auto fn_pos = h_lower.find("filename=\"");
                if (fn_pos != std::string::npos) {
                    is_file = true;
                    auto fn_end = h.find('"', fn_pos + 10);
                    if (fn_end != std::string::npos) {
                        filename = h.substr(fn_pos + 10, fn_end - fn_pos - 10);
                    }
                }
            } else if (starts_with(h_lower, "content-type:")) {
                ctype = trim(h.substr(13));
            }
        }

        if (is_file) {
            UploadedFile f;
            f.field_name = name;
            f.filename = filename;
            f.content_type = ctype.empty() ? "application/octet-stream" : ctype;
            f.data = std::move(part_body);
            req.files.push_back(std::move(f));
        } else if (!name.empty()) {
            req.form[name] = std::move(part_body);
        }
    }
}

inline void parse_multipart_spooled(Request& req,
                                   const std::string& content_type_header,
                                   const std::string& spooled_file,
                                   size_t max_file_memory_size,
                                   const std::string& temp_dir) {
    auto bpos = content_type_header.find("boundary=");
    if (bpos == std::string::npos) return;
    std::string bval = trim(content_type_header.substr(bpos + 9));
    auto semi = bval.find(';');
    if (semi != std::string::npos) {
        bval = trim(bval.substr(0, semi));
    }
    if (bval.size() >= 2 && bval.front() == '"' && bval.back() == '"') {
        bval = bval.substr(1, bval.size() - 2);
    }
    std::string boundary = "--" + bval;
    std::string delim = "\r\n" + boundary;

    std::ifstream in(spooled_file, std::ios::binary);
    if (!in) return;

    std::string window;
    char cbuf[65536];

    while (in) {
        in.read(cbuf, sizeof(cbuf));
        std::streamsize cnt = in.gcount();
        if (cnt <= 0) break;
        window.append(cbuf, static_cast<size_t>(cnt));
        if (window.find(boundary) != std::string::npos) break;
    }

    size_t init_pos = window.find(boundary);
    if (init_pos == std::string::npos) {
        in.close();
        std::remove(spooled_file.c_str());
        req.untrack_temp_file(spooled_file);
        return;
    }

    size_t cursor = init_pos + boundary.size();
    if (cursor + 1 < window.size() && window[cursor] == '-' && window[cursor + 1] == '-') {
        in.close();
        std::remove(spooled_file.c_str());
        req.untrack_temp_file(spooled_file);
        return;
    }
    if (cursor < window.size() && window[cursor] == '\r') cursor++;
    if (cursor < window.size() && window[cursor] == '\n') cursor++;
    window.erase(0, cursor);

    static std::atomic<uint64_t> s_part_counter{0};

    while (true) {
        while (window.find("\r\n\r\n") == std::string::npos && in) {
            in.read(cbuf, sizeof(cbuf));
            std::streamsize cnt = in.gcount();
            if (cnt <= 0) break;
            window.append(cbuf, static_cast<size_t>(cnt));
        }

        size_t hdr_end = window.find("\r\n\r\n");
        if (hdr_end == std::string::npos) {
            break;
        }

        std::string part_headers = window.substr(0, hdr_end);
        window.erase(0, hdr_end + 4);

        std::string name, filename, ctype;
        bool is_file = false;
        for (const auto& hline : split(part_headers, '\n')) {
            std::string h = trim(hline);
            std::string h_lower = to_lower(h);
            if (starts_with(h_lower, "content-disposition:")) {
                auto name_pos = h_lower.find("name=\"");
                if (name_pos != std::string::npos) {
                    auto name_end = h.find('"', name_pos + 6);
                    if (name_end != std::string::npos) {
                        name = h.substr(name_pos + 6, name_end - name_pos - 6);
                    }
                }
                auto fn_pos = h_lower.find("filename=\"");
                if (fn_pos != std::string::npos) {
                    is_file = true;
                    auto fn_end = h.find('"', fn_pos + 10);
                    if (fn_end != std::string::npos) {
                        filename = h.substr(fn_pos + 10, fn_end - fn_pos - 10);
                    }
                }
            } else if (starts_with(h_lower, "content-type:")) {
                ctype = trim(h.substr(13));
            }
        }

        std::string part_path;
        std::ofstream part_out;
        std::string part_data;
        size_t part_bytes_written = 0;

        if (is_file) {
            part_path = temp_dir + "/spool_part_" +
                        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                        "_" + std::to_string(++s_part_counter) + ".tmp";
            part_out.open(part_path, std::ios::binary);
        }

        bool part_done = false;
        bool is_end_boundary = false;

        while (!part_done) {
            size_t delim_pos = window.find(delim);
            if (delim_pos != std::string::npos) {
                if (is_file) {
                    if (delim_pos > 0) {
                        part_out.write(window.data(), delim_pos);
                        part_bytes_written += delim_pos;
                    }
                } else {
                    part_data.append(window.data(), delim_pos);
                }

                size_t after_delim = delim_pos + delim.size();
                while (window.size() < after_delim + 2 && in) {
                    in.read(cbuf, sizeof(cbuf));
                    std::streamsize cnt = in.gcount();
                    if (cnt <= 0) break;
                    window.append(cbuf, static_cast<size_t>(cnt));
                }

                if (after_delim + 1 < window.size() && window[after_delim] == '-' && window[after_delim + 1] == '-') {
                    is_end_boundary = true;
                    after_delim += 2;
                }
                if (after_delim < window.size() && window[after_delim] == '\r') after_delim++;
                if (after_delim < window.size() && window[after_delim] == '\n') after_delim++;

                window.erase(0, after_delim);
                part_done = true;
            } else {
                if (window.size() > delim.size()) {
                    size_t safe_len = window.size() - delim.size();
                    if (is_file) {
                        part_out.write(window.data(), safe_len);
                        part_bytes_written += safe_len;
                    } else {
                        part_data.append(window.data(), safe_len);
                    }
                    window.erase(0, safe_len);
                }

                in.read(cbuf, sizeof(cbuf));
                std::streamsize cnt = in.gcount();
                if (cnt <= 0) {
                    if (is_file) {
                        if (!window.empty()) {
                            part_out.write(window.data(), window.size());
                            part_bytes_written += window.size();
                        }
                    } else {
                        part_data.append(window);
                    }
                    window.clear();
                    part_done = true;
                    is_end_boundary = true;
                } else {
                    window.append(cbuf, static_cast<size_t>(cnt));
                }
            }
        }

        if (is_file) {
            part_out.close();
            UploadedFile f;
            f.field_name = name;
            f.filename = filename;
            f.content_type = ctype.empty() ? "application/octet-stream" : ctype;

            if (part_bytes_written <= max_file_memory_size) {
                std::ifstream pcheck(part_path, std::ios::binary);
                if (pcheck) {
                    f.data.assign((std::istreambuf_iterator<char>(pcheck)), std::istreambuf_iterator<char>());
                    pcheck.close();
                }
                std::remove(part_path.c_str());
            } else {
                f.temp_file_path = part_path;
                req.track_temp_file(part_path);
            }
            req.files.push_back(std::move(f));
        } else if (!name.empty()) {
            req.form[name] = std::move(part_data);
        }

        if (is_end_boundary) {
            break;
        }
    }

    in.close();
    std::remove(spooled_file.c_str());
    req.untrack_temp_file(spooled_file);
}

inline std::string read_full_request(Connection& conn,
                                     const ServerConfig& config,
                                     std::string* out_spooled_file = nullptr) {
    if (out_spooled_file) out_spooled_file->clear();
    std::string raw;
    char buf[8192];
    size_t header_end = std::string::npos;
    size_t content_length = 0;
    bool has_cl = false;
    std::string ctype;
    bool should_spool = false;
    std::string spool_path;
    std::ofstream spool_out;
    size_t total_body_read = 0;

    static std::atomic<uint64_t> s_spool_counter{0};
    std::string temp_dir = get_upload_temp_dir(config.upload_temp_dir);

    while (true) {
        if (!should_spool) {
            ssize_t n = conn.read(buf, sizeof(buf));
            if (n <= 0) break;
            raw.append(buf, static_cast<size_t>(n));

            if (header_end == std::string::npos) {
                header_end = raw.find("\r\n\r\n");
                if (header_end != std::string::npos) {
                    std::string header_part = to_lower(raw.substr(0, header_end));
                    auto cl_pos = header_part.find("content-length:");
                    if (cl_pos != std::string::npos) {
                        auto end_line = header_part.find("\r\n", cl_pos);
                        std::string cl_str = trim(header_part.substr(cl_pos + 15, end_line - (cl_pos + 15)));
                        try {
                            size_t idx = 0;
                            unsigned long long parsed_cl = std::stoull(cl_str, &idx, 10);
                            if (idx != cl_str.size() || parsed_cl > config.max_body_size) {
                                return "";  // Malformed or Payload Too Large
                            }
                            content_length = static_cast<size_t>(parsed_cl);
                            has_cl = true;
                        } catch (...) {
                            return "";  // Invalid or overflowing Content-Length
                        }
                    }
                    auto ct_pos = header_part.find("content-type:");
                    if (ct_pos != std::string::npos) {
                        auto end_line = header_part.find("\r\n", ct_pos);
                        ctype = trim(header_part.substr(ct_pos + 13, end_line - (ct_pos + 13)));
                    }

                    if (content_length > config.max_body_size) {
                        return "";  // Payload Too Large
                    }

                    bool is_multipart = (ctype.find("multipart/form-data") != std::string::npos);
                    bool is_octet = (ctype.find("application/octet-stream") != std::string::npos);
                    if (content_length > config.max_file_memory_size &&
                        (config.spool_files_to_disk || is_multipart || is_octet)) {
                        should_spool = true;

                        spool_path = temp_dir + "/peregrine_spool_" +
                                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                                     "_" + std::to_string(++s_spool_counter) + ".tmp";
                        spool_out.open(spool_path, std::ios::binary);
                        if (!spool_out) {
                            return "";
                        }

                        size_t body_already_in_raw = raw.size() - (header_end + 4);
                        if (body_already_in_raw > 0) {
                            spool_out.write(raw.data() + header_end + 4, body_already_in_raw);
                            total_body_read += body_already_in_raw;
                        }

                        std::string headers_only = raw.substr(0, header_end);
                        headers_only += "\r\n\r\n";
                        raw = std::move(headers_only);
                        if (out_spooled_file) {
                            *out_spooled_file = spool_path;
                        }

                        if (total_body_read >= content_length) {
                            spool_out.close();
                            break;
                        }
                    }
                }
            }

            if (!should_spool && header_end != std::string::npos) {
                size_t total_expected = header_end + 4 + (has_cl ? content_length : 0);
                if (raw.size() >= total_expected) {
                    break;
                }
            }
        } else {
            char spool_buf[65536];
            size_t to_read = sizeof(spool_buf);
            if (has_cl && total_body_read < content_length) {
                to_read = std::min(sizeof(spool_buf), content_length - total_body_read);
            }
            ssize_t n = conn.read(spool_buf, to_read);
            if (n <= 0) break;
            spool_out.write(spool_buf, n);
            total_body_read += static_cast<size_t>(n);

            if (has_cl && total_body_read >= content_length) {
                break;
            }
        }
    }

    if (should_spool) {
        spool_out.close();
        if (has_cl && total_body_read < content_length) {
            std::remove(spool_path.c_str());
            return "";
        }
    }

    return raw;
}

inline std::string read_full_request(Connection& conn, size_t max_body_size = 16 * 1024 * 1024) {
    ServerConfig cfg;
    cfg.max_body_size = max_body_size;
    return read_full_request(conn, cfg, nullptr);
}

inline Request parse_request(const std::string& raw,
                            size_t max_file_memory_size = 512 * 1024,
                            const std::string& upload_temp_dir = "",
                            const std::string& spooled_file = "") {
    Request req;
    if (raw.empty()) return req;

    std::istringstream stream(raw);
    std::string line;

    if (!std::getline(stream, line)) return req;
    if (!line.empty() && line.back() == '\r') line.pop_back();

    auto parts = split(line, ' ');
    if (parts.size() < 2) return req;
    req.method = parts[0];
    std::string target = parts[1];
    if (parts.size() >= 3) req.http_version = parts[2];

    auto qpos = target.find('?');
    req.raw_target = target;
    if (qpos != std::string::npos) {
        req.path = target.substr(0, qpos);
        req.query = parse_urlencoded(target.substr(qpos + 1));
    } else {
        req.path = target;
    }
    req.path = url_decode(req.path);

    while (std::getline(stream, line)) {
        if (line == "\r" || line.empty()) break;
        if (line.back() == '\r') line.pop_back();
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = to_lower(trim(line.substr(0, colon)));
        std::string val = trim(line.substr(colon + 1));
        if (key == "x-peregrine-spooled-body") continue;
        req.headers[key] = val;
    }

    std::string ctype = req.header("content-type");

    if (!spooled_file.empty()) {
        req.track_temp_file(spooled_file);
        std::string temp_dir = get_upload_temp_dir(upload_temp_dir);

        if (ctype.find("multipart/form-data") != std::string::npos) {
            parse_multipart_spooled(req, ctype, spooled_file, max_file_memory_size, temp_dir);
        } else {
            UploadedFile f;
            f.field_name = "file";
            std::string fn = req.header("x-filename");
            if (fn.empty()) {
                std::string cd = req.header("content-disposition");
                std::string cd_lower = to_lower(cd);
                auto fn_pos = cd_lower.find("filename=\"");
                if (fn_pos != std::string::npos) {
                    auto fn_end = cd.find('"', fn_pos + 10);
                    if (fn_end != std::string::npos) {
                        fn = cd.substr(fn_pos + 10, fn_end - fn_pos - 10);
                    }
                }
            }
            if (fn.empty()) fn = "upload.bin";
            f.filename = fn;
            f.content_type = ctype.empty() ? "application/octet-stream" : ctype;
            f.temp_file_path = spooled_file;
            req.files.push_back(std::move(f));
        }
    } else {
        std::ostringstream body_stream;
        body_stream << stream.rdbuf();
        req.body = body_stream.str();

        if (ctype.find("application/x-www-form-urlencoded") != std::string::npos) {
            req.form = parse_urlencoded(req.body);
        } else if (ctype.find("multipart/form-data") != std::string::npos) {
            parse_multipart(req, ctype);
        } else if (ctype.find("application/octet-stream") != std::string::npos && !req.body.empty()) {
            UploadedFile f;
            f.field_name = "file";
            std::string fn = req.header("x-filename");
            if (fn.empty()) fn = "upload.bin";
            f.filename = fn;
            f.content_type = ctype;
            f.data = req.body;
            req.files.push_back(std::move(f));
        }
    }

    if (req.headers.count("cookie")) {
        for (const auto& c : split(req.headers["cookie"], ';')) {
            auto eq = c.find('=');
            if (eq == std::string::npos) continue;
            req.cookies[trim(c.substr(0, eq))] = trim(c.substr(eq + 1));
        }
    }

    return req;
}

inline std::string status_reason(int status) {
    static const std::map<int, std::string> reasons = {
        {200, "OK"},
        {201, "Created"},
        {202, "Accepted"},
        {204, "No Content"},
        {301, "Moved Permanently"},
        {302, "Found"},
        {304, "Not Modified"},
        {307, "Temporary Redirect"},
        {308, "Permanent Redirect"},
        {400, "Bad Request"},
        {401, "Unauthorized"},
        {403, "Forbidden"},
        {404, "Not Found"},
        {405, "Method Not Allowed"},
        {409, "Conflict"},
        {413, "Payload Too Large"},
        {415, "Unsupported Media Type"},
        {429, "Too Many Requests"},
        {500, "Internal Server Error"},
        {501, "Not Implemented"},
        {502, "Bad Gateway"},
        {503, "Service Unavailable"},
        {504, "Gateway Timeout"}
    };
    auto it = reasons.find(status);
    return (it != reasons.end()) ? it->second : "OK";
}

inline std::string serialize_response_headers(const Response& res) {
    std::ostringstream out;
    out << "HTTP/1.1 " << res.status << " " << status_reason(res.status) << "\r\n";

    for (const auto& item : res.headers) {
        const std::string& k = item.first;
        const std::string& v = item.second;
        out << k << ": " << v << "\r\n";
    }
    for (const auto& c : res.raw_set_cookies) {
        out << "Set-Cookie: " << c << "\r\n";
    }

    if (!res.is_stream()) {
        out << "Content-Length: " << res.body.size() << "\r\n";
    }
    out << "Connection: close\r\n\r\n";
    return out.str();
}

inline std::string serialize_response(const Response& res, bool head_only = false) {
    std::string out = serialize_response_headers(res);
    if (!head_only && !res.is_stream()) {
        out += res.body;
    }
    return out;
}

}  // namespace detail
}  // namespace peregrine
