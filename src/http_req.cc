#include "motis/http_req.h"

#include <array>
#include <cstdlib>
#include <filesystem>

#include "boost/asio/awaitable.hpp"
#include "boost/asio/cancel_after.hpp"
#include "boost/asio/co_spawn.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/ssl.hpp"
#include "boost/asio/use_awaitable.hpp"
#include "boost/beast/core.hpp"
#include "boost/beast/http.hpp"
#include "boost/beast/http/dynamic_body.hpp"
#include "boost/beast/ssl/ssl_stream.hpp"
#include "boost/beast/version.hpp"
#include "boost/iostreams/copy.hpp"
#include "boost/iostreams/filter/gzip.hpp"
#include "boost/iostreams/filtering_stream.hpp"
#include "boost/iostreams/filtering_streambuf.hpp"
#include "boost/url/url.hpp"

#include "utl/verify.h"

namespace motis {

namespace beast = boost::beast;
namespace http = beast::http;
namespace asio = boost::asio;
namespace ssl = asio::ssl;

template <typename Stream>
asio::awaitable<http_response> req(Stream&&,
                                   boost::urls::url const&,
                                   std::map<std::string, std::string> const&,
                                   std::optional<std::string> const& body,
                                   std::size_t body_limit = kBodySizeLimit);

asio::awaitable<http_response> req_no_tls(
    boost::urls::url const& url,
    std::map<std::string, std::string> const& headers,
    std::optional<std::string> const& body,
    std::chrono::seconds const timeout,
    std::optional<proxy> const& proxy) {
  auto executor = co_await asio::this_coro::executor;
  auto resolver = asio::ip::tcp::resolver{executor};
  auto stream = beast::tcp_stream{executor};

  auto const host = proxy ? proxy->host_ : url.host();
  auto const port =
      proxy ? proxy->port_ : std::string{url.has_port() ? url.port() : "80"};
  auto const results = co_await resolver.async_resolve(
      host, port, asio::cancel_after(timeout, asio::use_awaitable));

  stream.expires_after(timeout);

  co_await stream.async_connect(results);
  co_return co_await req(std::move(stream), url, headers, body);
}

static ssl::context& feed_tls_context() {
  // The bundled LibreSSL resolves its default CA path relative to the
  // working directory. Load the system bundle once from a trusted path.
  static auto ctx = [] {
    auto result = ssl::context{ssl::context::tls_client};
    auto const* file = std::getenv("SSL_CERT_FILE");
    auto const path = std::filesystem::path{
        file == nullptr ? "/etc/ssl/certs/ca-certificates.crt" : file};
    if (!path.is_absolute()) {
      throw std::invalid_argument{"SSL_CERT_FILE must be an absolute path"};
    }
    result.load_verify_file(path.string());
    result.set_verify_mode(ssl::verify_peer);
    return result;
  }();
  return ctx;
}

asio::awaitable<http_response> req_tls(
    boost::urls::url const& url,
    std::map<std::string, std::string> const& headers,
    std::optional<std::string> const& body,
    std::chrono::seconds const timeout,
    std::optional<proxy> const& proxy,
    bool const verify_peer = false,
    std::size_t const body_limit = kBodySizeLimit) {
  auto local = std::optional<ssl::context>{};
  if (!verify_peer) {
    local.emplace(ssl::context::tls_client);
    local->set_default_verify_paths();
    local->set_verify_mode(ssl::verify_none);
    local->set_options(ssl::context::default_workarounds |
                       ssl::context::single_dh_use);
  }
  auto& ssl_ctx = verify_peer ? feed_tls_context() : *local;

  auto executor = co_await asio::this_coro::executor;
  auto resolver = asio::ip::tcp::resolver{executor};
  auto stream = ssl::stream<beast::tcp_stream>{executor, ssl_ctx};

  auto const target_port = std::string{url.has_port() ? url.port() : "443"};
  auto const target_host = url.host();
  if (verify_peer) {
    stream.set_verify_callback(ssl::host_name_verification{target_host});
  }

  auto const results = co_await resolver.async_resolve(
      proxy ? proxy->host_ : target_host, proxy ? proxy->port_ : target_port,
      asio::cancel_after(timeout, asio::use_awaitable));

  stream.next_layer().expires_after(timeout);

  co_await beast::get_lowest_layer(stream).async_connect(results);

  if (proxy && proxy->use_connect_) {
    co_await http_CONNECT(stream, url, proxy);
  }

  if (!SSL_set_tlsext_host_name(stream.native_handle(),
                                const_cast<char*>(target_host.c_str()))) {
    throw boost::system::system_error{
        {static_cast<int>(::ERR_get_error()), asio::error::get_ssl_category()}};
  }

  co_await stream.async_handshake(ssl::stream_base::client);
  co_return co_await req(std::move(stream), url, headers, body, body_limit);
}

template <typename Stream>
asio::awaitable<http_response> req(
    Stream&& stream,
    boost::urls::url const& url,
    std::map<std::string, std::string> const& headers,
    std::optional<std::string> const& body,
    std::size_t const body_limit) {
  auto req = http::request<http::string_body>{
      body ? http::verb::post : http::verb::get, url.encoded_target(), 11};
  req.set(http::field::host, url.host());
  req.set(http::field::user_agent, BOOST_BEAST_VERSION_STRING);
  req.set(http::field::accept_encoding, "gzip");
  for (auto const& [k, v] : headers) {
    req.set(k, v);
  }

  if (body) {
    req.body() = *body;
    req.prepare_payload();
  }

  co_await http::async_write(stream, req);

  auto p = http::response_parser<http::dynamic_body>{};
  p.eager(true);
  p.body_limit(body_limit);

  auto buffer = beast::flat_buffer{};
  co_await http::async_read(stream, buffer, p);

  auto ec = beast::error_code{};
  beast::get_lowest_layer(stream).socket().shutdown(
      asio::ip::tcp::socket::shutdown_both, ec);
  co_return p.release();
}

asio::awaitable<http::response<http::dynamic_body>> http_GET(
    boost::urls::url url,
    std::map<std::string, std::string> const& headers,
    std::chrono::seconds const timeout,
    std::optional<proxy> const& proxy) {
  auto n_redirects = 0U;
  auto next_url = url;
  while (n_redirects < 3U) {
    auto const use_tls = next_url.scheme_id() == boost::urls::scheme::https;
    auto const res = co_await (
        use_tls ? req_tls(next_url, headers, std::nullopt, timeout, proxy)
                : req_no_tls(next_url, headers, std::nullopt, timeout, proxy));
    auto const code = res.base().result_int();
    if (code >= 300 && code < 400) {
      next_url = boost::urls::url{res.base()["Location"]};
      ++n_redirects;
      continue;
    } else {
      co_return res;
    }
  }
  throw utl::fail(R"(too many redirects: "{}", latest="{}")",
                  fmt::streamed(url), fmt::streamed(next_url));
}

asio::awaitable<http_response> http_feed_GET(
    boost::urls::url url,
    std::map<std::string, std::string> const& headers,
    std::chrono::seconds const timeout,
    std::size_t const body_limit) {
  auto const host = url.host();
  utl::verify_silent<std::invalid_argument>(
      url.scheme_id() == boost::urls::scheme::https && !host.empty() &&
          host.find('\0') == std::string::npos && !url.has_userinfo() &&
          !url.has_fragment(),
      "live feed URL requires an HTTPS host without user info or a fragment");
  co_return co_await req_tls(url, headers, std::nullopt, timeout, std::nullopt,
                             /*verify_peer=*/true, body_limit);
}

asio::awaitable<http::response<http::dynamic_body>> http_POST(
    boost::urls::url url,
    std::map<std::string, std::string> const& headers,
    std::string const& body,
    std::chrono::seconds timeout,
    std::optional<proxy> const& proxy) {
  auto n_redirects = 0U;
  auto next_url = url;
  while (n_redirects < 3U) {
    auto const use_tls = next_url.scheme_id() == boost::urls::scheme::https;
    auto const res = co_await (
        use_tls ? req_tls(next_url, headers, body, timeout, proxy)
                : req_no_tls(next_url, headers, body, timeout, proxy));
    auto const code = res.base().result_int();
    if (code >= 300 && code < 400) {
      next_url = boost::urls::url{res.base()["Location"]};
      ++n_redirects;
      continue;
    } else {
      co_return res;
    }
  }
  throw utl::fail(R"(too many redirects: "{}", latest="{}")",
                  fmt::streamed(url), fmt::streamed(next_url));
}

std::string get_http_body(http_response const& res) {
  auto body = beast::buffers_to_string(res.body().data());
  if (res[http::field::content_encoding] == "gzip") {
    auto const src = boost::iostreams::array_source{body.data(), body.size()};
    auto is = boost::iostreams::filtering_istream{};
    auto os = std::stringstream{};
    is.push(boost::iostreams::gzip_decompressor{});
    is.push(src);
    boost::iostreams::copy(is, os);
    body = os.str();
  }
  return body;
}

std::string get_http_body(http_response const& res, std::size_t const limit) {
  utl::verify_silent<std::length_error>(res.body().size() <= limit,
                                        "live feed exceeds body limit");
  auto const encoding = res[http::field::content_encoding];
  utl::verify_silent(res.count(http::field::content_encoding) <= 1U,
                     "live feed has several content encodings");
  if (encoding.empty() || beast::iequals(encoding, "identity")) {
    return beast::buffers_to_string(res.body().data());
  }
  utl::verify_silent(beast::iequals(encoding, "gzip"),
                     "unsupported live feed content encoding");
  auto const body = beast::buffers_to_string(res.body().data());
  auto input = boost::iostreams::filtering_istream{};
  input.push(boost::iostreams::gzip_decompressor{});
  input.push(boost::iostreams::array_source{body.data(), body.size()});
  input.exceptions(std::ios::badbit);
  auto decoded = std::string{};
  auto buffer = std::array<char, 8192>{};
  while (input) {
    input.read(buffer.data(), buffer.size());
    auto const size = static_cast<std::size_t>(input.gcount());
    utl::verify_silent<std::length_error>(
        size <= limit - decoded.size(),
        "expanded live feed exceeds body limit");
    decoded.append(buffer.data(), size);
  }
  return decoded;
}

}  // namespace motis
