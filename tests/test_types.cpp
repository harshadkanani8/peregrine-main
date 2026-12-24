// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 Harshad Kanani. All rights reserved.

#include "test_framework.hpp"
#include "peregrine/types.hpp"
#include <fstream>

using namespace peregrine;

TEST_CASE(TypesSuite, GuessMimeTypes) {
    EXPECT_EQ(guess_mime_type("index.html"), "text/html; charset=utf-8");
    EXPECT_EQ(guess_mime_type("style.css"), "text/css; charset=utf-8");
    EXPECT_EQ(guess_mime_type("app.js"), "application/javascript; charset=utf-8");
    EXPECT_EQ(guess_mime_type("module.mjs"), "application/javascript; charset=utf-8");
    EXPECT_EQ(guess_mime_type("data.json"), "application/json");
    EXPECT_EQ(guess_mime_type("image.png"), "image/png");
    EXPECT_EQ(guess_mime_type("PHOTO.JPG"), "image/jpeg");
    EXPECT_EQ(guess_mime_type("photo.jpeg"), "image/jpeg");
    EXPECT_EQ(guess_mime_type("icon.svg"), "image/svg+xml");
    EXPECT_EQ(guess_mime_type("anim.gif"), "image/gif");
    EXPECT_EQ(guess_mime_type("pic.webp"), "image/webp");
    EXPECT_EQ(guess_mime_type("doc.pdf"), "application/pdf");
    EXPECT_EQ(guess_mime_type("app.wasm"), "application/wasm");
    EXPECT_EQ(guess_mime_type("video.mp4"), "video/mp4");
    EXPECT_EQ(guess_mime_type("archive.zip"), "application/zip");
    EXPECT_EQ(guess_mime_type("unknown.xyz123"), "application/octet-stream");
    EXPECT_EQ(guess_mime_type("no_extension"), "application/octet-stream");
}

TEST_CASE(TypesSuite, UploadedFileStructure) {
    UploadedFile f;
    EXPECT_TRUE(f.empty());
    EXPECT_EQ(f.size(), static_cast<size_t>(0));

    f.field_name = "avatar";
    f.filename = "avatar.png";
    f.content_type = "image/png";
    f.data = "FAKE_BINARY_PNG_DATA_12345";

    EXPECT_FALSE(f.empty());
    EXPECT_EQ(f.size(), static_cast<size_t>(26));
    EXPECT_EQ(f.field_name, "avatar");
    EXPECT_EQ(f.filename, "avatar.png");
    EXPECT_EQ(f.content_type, "image/png");

    std::string tmp_path = "test_upload_output.tmp";
    EXPECT_TRUE(f.save(tmp_path));

    std::ifstream in(tmp_path, std::ios::binary);
    EXPECT_TRUE(in.is_open());
    std::string read_back((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(read_back, f.data);
    in.close();
    std::remove(tmp_path.c_str());
}

TEST_CASE(TypesSuite, ServerConfigDefaults) {
    ServerConfig cfg;
    EXPECT_TRUE(cfg.protocol == Protocol::HTTP);
    EXPECT_EQ(cfg.host, "0.0.0.0");
    EXPECT_EQ(cfg.port, 5000);
    EXPECT_EQ(cfg.backlog, 128);
    EXPECT_EQ(cfg.max_body_size, static_cast<size_t>(64 * 1024 * 1024));
    EXPECT_EQ(cfg.thread_pool_size, static_cast<size_t>(8));
    EXPECT_EQ(cfg.max_queue_size, static_cast<size_t>(64));
    EXPECT_EQ(cfg.socket_timeout_seconds, 10);
    EXPECT_EQ(cfg.max_file_memory_size, static_cast<size_t>(512 * 1024));
    EXPECT_FALSE(cfg.spool_files_to_disk);
    EXPECT_EQ(cfg.upload_temp_dir, "");
    EXPECT_TRUE(cfg.hardware_private_key == nullptr);
    EXPECT_EQ(cfg.ssl_cipher_list, "");
    EXPECT_EQ(cfg.ssl_ciphersuites, "");
    EXPECT_EQ(cfg.ssl_groups_list, "");
    EXPECT_EQ(cfg.ssl_options_flags, 0L);
}

TEST_CASE(TypesSuite, ServerConfigSslCipherConfiguration) {
    ServerConfig cfg;
    cfg.ssl_groups_list = "P-256";
    cfg.ssl_cipher_list = "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384";
    cfg.ssl_ciphersuites = "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256";
    cfg.ssl_options_flags = 0x10;

    EXPECT_EQ(cfg.ssl_groups_list, "P-256");
    EXPECT_EQ(cfg.ssl_cipher_list, "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384");
    EXPECT_EQ(cfg.ssl_ciphersuites, "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256");
    EXPECT_EQ(cfg.ssl_options_flags, 0x10L);

    ServerConfig helper_cfg;
    helper_cfg.configure_ecdsa_p256_ciphers();
    EXPECT_EQ(helper_cfg.ssl_groups_list, "P-256");
    EXPECT_EQ(helper_cfg.ssl_cipher_list, "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384");
    EXPECT_EQ(helper_cfg.ssl_ciphersuites, "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256");
}

TEST_CASE(TypesSuite, UploadedFileSpooledAndStreamOps) {
    // 1. In-memory stream & get_data
    UploadedFile mem_file;
    mem_file.filename = "hello.txt";
    mem_file.data = "in-memory-payload";
    EXPECT_TRUE(mem_file.is_in_memory());
    EXPECT_EQ(mem_file.get_data(), "in-memory-payload");
    {
        auto stream = mem_file.open_stream();
        std::string streamed((std::istreambuf_iterator<char>(*stream)), std::istreambuf_iterator<char>());
        EXPECT_EQ(streamed, "in-memory-payload");
    }

    // 2. Spooled temp file save, size, get_data, open_stream, and move_to
    std::string spool_path = "test_spooled_src.tmp";
    std::string dest_path = "test_spooled_dst.tmp";
    {
        std::ofstream out(spool_path, std::ios::binary);
        out << "spooled-disk-payload-98765";
    }

    UploadedFile spooled;
    spooled.filename = "firmware.bin";
    spooled.temp_file_path = spool_path;
    EXPECT_FALSE(spooled.is_in_memory());
    EXPECT_FALSE(spooled.empty());
    EXPECT_EQ(spooled.size(), static_cast<size_t>(26));
    EXPECT_EQ(spooled.get_data(), "spooled-disk-payload-98765");
    {
        auto stream = spooled.open_stream();
        std::string streamed((std::istreambuf_iterator<char>(*stream)), std::istreambuf_iterator<char>());
        EXPECT_EQ(streamed, "spooled-disk-payload-98765");
    }

    EXPECT_TRUE(spooled.move_to(dest_path));
    EXPECT_TRUE(spooled.temp_file_path.empty());
    std::ifstream moved_in(dest_path, std::ios::binary);
    EXPECT_TRUE(moved_in.is_open());
    std::string moved_data((std::istreambuf_iterator<char>(moved_in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(moved_data, "spooled-disk-payload-98765");
    moved_in.close();

    std::remove(spool_path.c_str());
    std::remove(dest_path.c_str());
}
