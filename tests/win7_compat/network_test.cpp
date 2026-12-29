#include "coral/net/win7_https.h"
#include "coral/translation/translation_session.h"
#include "coralnet.h"
#include "tencent_protocol.h"
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

coralnet::NetResult download(const std::string& url, const std::filesystem::path& path)
{
    std::promise<coralnet::NetResult> result;
    auto future = result.get_future();
    coralnet::DownloadCallbacks callbacks;
    callbacks.onFinish = [&](auto response) { result.set_value(std::move(response)); };
    auto request = coralnet::asyncDownload(url, path.u8string(), std::move(callbacks), 4000);
    return future.get();
}

void check_policy(const std::filesystem::path& path)
{
    using namespace coral::net::win7;
    const auto* info = curl_version_info(CURLVERSION_NOW);
    require(info && info->ssl_version && std::string(info->ssl_version).find("Schannel") != std::string::npos,
        "Expected Windows Schannel");
    require(!configure_https(nullptr), "Missing easy handle was accepted");
    require(secure_connection_failed(CURLE_PEER_FAILED_VERIFICATION) &&
        secure_connection_failed(CURLE_SSL_CONNECT_ERROR) && !secure_connection_failed(CURLE_OPERATION_TIMEDOUT),
        "Wrong TLS error mapping");
    coral::translation::TranslationSession session;
    require(session.begin(L"测试", true), "Cannot start translation");
    require(session.accept({session.request().id, coral::translation::Status::kFailed, {},
        coral::translation::Failure::kSecureConnection}), "TLS result lost");
    require(session.translations().empty() && session.hint().find(L"TLS 1.2") != std::wstring::npos,
        "Translation should explain a TLS failure");
    session.reset();
    require(!session.active(), "Translation did not return to ordinary input");
    std::ofstream(path, std::ios::binary) << "preserve";
    for (const char* url : {"http://127.0.0.1:1/", "file:///not-used", "ftp://127.0.0.1/"}) {
        require(download(url, path).errorCode == coralnet::NetError::SslError, "Unsafe download scheme");
    }
    require(std::filesystem::file_size(path) == 8, "Invalid URL truncated the destination");
    coralnet::RequestOptions options;
    options.url = "https://127.0.0.1:1/";
    options.verifyPeer = false;
    coralnet::NetResult result;
    coralnet::syncRequest(coralnet::HttpMethod::Get, options, &result);
    require(result.errorCode == coralnet::NetError::SslError, "Peer verification disabled");
    std::cout << "PASS Schannel, TLS failures, translation recovery and HTTPS-only downloads\n";
}

void check_local_peer(const std::filesystem::path& path, const std::string& port)
{
    require(!port.empty() && port.find_first_not_of("0123456789") == std::string::npos &&
        std::stoul(port) <= 65535, "Expected local port");
    const std::string url = "https://127.0.0.1:" + port + "/";
    coralnet::RequestOptions options;
    options.url = url;
    options.timeoutMs = 4000;
    coralnet::NetResult result;
    coralnet::syncRequest(coralnet::HttpMethod::Get, options, &result);
    require(!result.success && result.errorCode == coralnet::NetError::SslError,
        "Catalog accepted an untrusted certificate or did not attempt TLS");
    require(download(url, path).errorCode == coralnet::NetError::SslError,
        "File download did not reject the test certificate");
    require(std::filesystem::file_size(path) == 0, "Unexpected data from untrusted peer");
    coral::speech::HttpRequest request{url, {}, "fixture"};
    coral::speech::RequestControl control{std::chrono::seconds(4)};
    const auto reply = coral::speech::detail::send_https(request, control);
    require(reply.failure == coral::speech::Failure::kSecureConnection && reply.body.empty(),
        "Speech did not report the TLS error");
    std::cout << "PASS untrusted peer rejected by catalog, download and speech\n";
}
} // 匿名命名空间结束

int main(int argc, char** argv)
{
    try {
        require(argc == 1 || argc == 2, "Expected optional loopback port");
        const auto path = std::filesystem::current_path() / L"在线词库测试.tmp";
        require(!std::filesystem::exists(path), "Test destination already exists");
        check_policy(path);
        if (argc == 2) check_local_peer(path, argv[1]);
        std::filesystem::remove(path);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
