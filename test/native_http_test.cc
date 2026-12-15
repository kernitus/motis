#include "gtest/gtest.h"

#include "boost/asio/co_spawn.hpp"
#include "boost/asio/io_context.hpp"
#include "boost/asio/use_future.hpp"
#include "boost/iostreams/device/back_inserter.hpp"
#include "boost/iostreams/filter/gzip.hpp"
#include "boost/iostreams/filtering_stream.hpp"

#include "motis/http_req.h"

namespace motis {
namespace {

http_response response(std::string_view const body,
                       std::string_view const encoding = {}) {
  auto result = http_response{http::status::ok, 11};
  if (!encoding.empty()) {
    result.set(http::field::content_encoding, encoding);
  }
  auto const buffer = boost::asio::buffer(body.data(), body.size());
  result.body().commit(
      boost::asio::buffer_copy(result.body().prepare(body.size()), buffer));
  return result;
}

std::string compress(std::string_view const body) {
  auto compressed = std::string{};
  auto stream = boost::iostreams::filtering_ostream{};
  stream.push(boost::iostreams::gzip_compressor{});
  stream.push(boost::iostreams::back_inserter(compressed));
  stream.write(body.data(), body.size());
  stream.reset();
  return compressed;
}

TEST(native_http, rejects_insecure_and_invalid_feed_urls) {
  for (auto const* url :
       {"http://example.test/", "https:/", "https://user@example.test/",
        "https://example.test/#fragment"}) {
    auto context = boost::asio::io_context{};
    auto const headers = std::map<std::string, std::string>{};
    auto received =
        boost::asio::co_spawn(context,
                              http_feed_GET(boost::urls::url{url}, headers,
                                            std::chrono::seconds{1}, 1024U),
                              boost::asio::use_future);
    context.run();
    EXPECT_THROW(received.get(), std::invalid_argument);
  }
}

TEST(native_http, applies_the_byte_limit_to_identity_bodies) {
  auto const body = response("abc", "identity");
  EXPECT_EQ("abc", get_http_body(body, 3U));
  EXPECT_THROW(get_http_body(body, 2U), std::length_error);
  EXPECT_EQ("", get_http_body(response(""), 0U));
}

TEST(native_http, applies_the_byte_limit_to_expanded_bodies) {
  auto const data = std::string(20000, 'a');
  auto const compressed = compress(data);
  ASSERT_LT(compressed.size(), data.size());
  auto const body = response(compressed, "GZip");
  EXPECT_EQ(data, get_http_body(body, data.size()));
  EXPECT_THROW(get_http_body(body, data.size() - 1U), std::length_error);
}

TEST(native_http, rejects_bad_gzip_and_unsupported_content_encodings) {
  auto const compressed = compress("test data");
  EXPECT_THROW(get_http_body(response("corrupt", "gzip"), 1024U),
               std::ios_base::failure);
  EXPECT_THROW(
      get_http_body(
          response(compressed.substr(0, compressed.size() - 1U), "gzip"),
          1024U),
      std::ios_base::failure);
  EXPECT_THROW(get_http_body(response("abc", "deflate"), 1024U),
               std::runtime_error);
  auto body = response("abc", "identity");
  body.insert(http::field::content_encoding, "gzip");
  EXPECT_THROW(get_http_body(body, 1024U), std::runtime_error);
}

}  // namespace
}  // namespace motis
