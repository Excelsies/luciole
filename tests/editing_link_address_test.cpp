#include "editing/link_address.h"
#include "test_check.h"

#include <print>
#include <string>

// What a link of a document may open.
int main() {
  using luciole::editing::openableAddress;
  const auto same = [](const std::string& address) { return openableAddress(address) == address; };
  TEST_CHECK(same("https://example.org") && same("http://example.org/a?b=c&d#e") && same("HTTPS://Example.org/"));
  TEST_CHECK(same("https://example.org/%20x") && same("https://[::1]:8080/"));

  // Neither a program nor a file, whatever it is called.
  for (const auto* target :
       {"",
        "#part",
        "docs/a.md",
        "/etc/passwd",
        "../a.desktop",
        "file:///etc/passwd",
        "javascript:alert(1)",
        "data:text/html,x",
        "smb://host/share",
        "trash:///",
        "ssh://host",
        "vscode://x",
        "//example.org/a",
        "https:",
        "https://",
        "http:///etc/passwd",
        "https:example.org",
        "mailto:",
        "mailto:nobody",
        "mailto:/a@b.org",
        "mailto://h//x:99999z@",
        "https://a.org/%zz",
        "https://a.org:99999/"}) {
    TEST_CHECK(!openableAddress(target));
  }
  TEST_CHECK(!openableAddress("https://example.org/a b") && !openableAddress("https://example.org/\n"));
  TEST_CHECK(!openableAddress(" https://example.org") && !openableAddress(std::string("https://a.org/\0b", 16)));
  TEST_CHECK(!openableAddress("https://example.org/\x7F"));
  TEST_CHECK(
      same("https://a.org/" + std::string(2034, 'a')) && !openableAddress("https://a.org/" + std::string(2035, 'a'))
  );

  // A mail address loses what the link adds, such as a file to attach.
  TEST_CHECK(openableAddress("mailto:a@b.org") == "mailto:a@b.org");
  TEST_CHECK(openableAddress("mailto:a@b.org?attach=/etc/passwd&subject=x") == "mailto:a@b.org");
  TEST_CHECK(openableAddress("MAILTO:a@b.org#x") == "mailto:a@b.org");
  std::println("link addresses: all checks passed");
  return 0;
}
