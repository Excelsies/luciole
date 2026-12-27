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
        "https://a.org:99999/"}) {
    TEST_CHECK(!openableAddress(target));
  }
  TEST_CHECK(!openableAddress("https://example.org/\n"));
  TEST_CHECK(
      !openableAddress(" https://example.org")
      && !openableAddress("https://exa mple.org/")
      && !openableAddress(std::string("https://a.org/\0b", 16))
  );
  TEST_CHECK(!openableAddress("https://example.org/\x7F"));
  TEST_CHECK(
      same("https://a.org/" + std::string(2034, 'a')) && !openableAddress("https://a.org/" + std::string(2035, 'a'))
  );

  // A mail address loses what the link adds, such as a file to attach.
  TEST_CHECK(openableAddress("mailto:a@b.org") == "mailto:a@b.org");
  TEST_CHECK(openableAddress("mailto:a@b.org?attach=/etc/passwd&subject=x") == "mailto:a@b.org");
  TEST_CHECK(openableAddress("MAILTO:a@b.org#x") == "mailto:a@b.org");
  // Codes in it are read before it is judged, and nothing but the address itself is left.
  TEST_CHECK(openableAddress("mailto:first.last%40b.org") == "mailto:first.last@b.org");
  TEST_CHECK(openableAddress("mailto:a+b_c-d~e=f@b.org") == "mailto:a+b_c-d~e=f@b.org");
  for (const auto* target :
       {"mailto:a@b.org%0Abcc:x@y.org", "mailto:a@b.org%3Fattach=/etc/passwd", "mailto:a@b.org&attach=/etc/passwd",
        "mailto:a@b.org',attachment='/etc/passwd", "mailto:a@b.org,c@d.org", "mailto:a%00@b.org",
        "mailto:a@b.org\xE2\x80\xAEx", "mailto:a b@c.org", "mailto:a%20b@c.org", "mailto:a%25@b.org",
        "mailto:j\xC3\xBC@b.org", "mailto:a@b%FF.org", "mailto:a@b org", "mailto:@b.org", "mailto:a@"}) {
    TEST_CHECK(!openableAddress(target));
  }

  // A hyphen in two bytes, which is no UTF-8, does not become the name of another host.
  TEST_CHECK(openableAddress("mailto:a@b%2D.org") == "mailto:a@b-.org" && !openableAddress("mailto:a@b%C0%AD.org"));
  // The first byte of a character of six at the end of the memory GLib takes for this one: nothing is read past it.
  TEST_CHECK(!openableAddress("mailto:" + std::string(120, 'a') + "@b.%FC"));
  TEST_CHECK(openableAddress("mailto:o'keeper@b.org") == "mailto:o'keeper@b.org");
  TEST_CHECK(openableAddress("mailto:o%27keeper@b.org") == "mailto:o'keeper@b.org");
  // The host of one goes by the name it is looked up by, as that of a web page does.
  for (const auto* target : {"mailto:a@b\xC3\xBC.org", "mailto:a@b%C3%BC.org"}) {
    TEST_CHECK(openableAddress(target) == "mailto:a@xn--b-eha.org");
  }

  // A blank and a % that starts no code are shown and opened as their codes.
  TEST_CHECK(openableAddress("https://a.org/My File.pdf") == "https://a.org/My%20File.pdf");
  TEST_CHECK(openableAddress("https://a.org/?q=50%") == "https://a.org/?q=50%25");
  TEST_CHECK(openableAddress("https://a.org/%zz%4") == "https://a.org/%25zz%254");
  TEST_CHECK(openableAddress("https://a.org/%%41%41") == "https://a.org/%25%41%41");

  // What cannot be seen, or looks like a blank, is shown and opened as its code.
  const auto path = [](const std::string& text) { return openableAddress("https://a.org/" + text + "b"); };
  const auto is = [](const std::string& text) { return "https://a.org/" + text + "b"; };
  TEST_CHECK(path("\xE2\x80\xAE") == is("%E2%80%AE")); // the text goes the other way
  TEST_CHECK(path("\xE2\x81\xA6") == is("%E2%81%A6"));
  TEST_CHECK(path("\xE2\x80\x8B") == is("%E2%80%8B")); // no width
  TEST_CHECK(path("\xEF\xBB\xBF") == is("%EF%BB%BF"));
  TEST_CHECK(path("\xC2\xAD") == is("%C2%AD"));        // a soft hyphen
  TEST_CHECK(path("\xE2\x80\xA8") == is("%E2%80%A8")); // a line of its own
  TEST_CHECK(path("\xC2\x85") == is("%C2%85"));
  TEST_CHECK(path("\xC2\xA0") == is("%C2%A0")); // blanks
  TEST_CHECK(path("\xE3\x80\x80") == is("%E3%80%80"));
  TEST_CHECK(path("\xE2\xA0\x80") == is("%E2%A0%80"));
  TEST_CHECK(path("\xE3\x85\xA4") == is("%E3%85%A4"));
  TEST_CHECK(path("\xEF\xB8\x8F") == is("%EF%B8%8F")); // the form of the character before it
  TEST_CHECK(path("\xEE\x80\x80") == is("%EE%80%80")); // private use
  TEST_CHECK(path("\xCD\xB8") == is("%CD%B8"));        // no character yet
  TEST_CHECK(path("\\") == is("%5C"));
  TEST_CHECK(path("\xE2\x80\xA9") == is("%E2%80%A9")); // a paragraph of its own
  TEST_CHECK(path("\xCD\x8F") == is("%CD%8F"));        // joins marks
  TEST_CHECK(path("\xEF\xBE\xA0") == is("%EF%BE%A0")); // Hangul that is left empty
  TEST_CHECK(path("\xE1\x85\x9F\xE1\x85\xA0") == is("%E1%85%9F%E1%85%A0"));
  TEST_CHECK(path("\xE1\x9E\xB4\xE1\x9E\xB5") == is("%E1%9E%B4%E1%9E%B5")); // Khmer vowels that are not written
  TEST_CHECK(path("\xE1\xA0\x8B") == is("%E1%A0%8B"));                      // and forms again
  TEST_CHECK(path("\xF3\xA0\x84\x80") == is("%F3%A0%84%80"));
  TEST_CHECK(openableAddress("https://a.org?\xE2\x80\xAE") == "https://a.org?%E2%80%AE");
  TEST_CHECK(openableAddress("https://u\xE2\x80\xAE@a.org/") == "https://u%E2%80%AE@a.org/");
  TEST_CHECK(
      path(
          "\xC3\xBC\xE6\x97\xA5"
          "e\xCC\x81"
      )
      == is(
          "\xC3\xBC\xE6\x97\xA5"
          "e\xCC\x81"
      )
  ); // letters are seen
  TEST_CHECK(!path("\xFF") && !path("\xC3"));

  // A host with letters like those of another is shown by the name it is looked up by.
  TEST_CHECK(openableAddress("https://\xD0\xB0pple.com/a") == "https://xn--pple-43d.com/a");
  TEST_CHECK(
      openableAddress(
          "https://u:p@b\xC3\xBC"
          "cher.example:81/b\xC3\xBC"
      )
      == "https://u:p@xn--bcher-kva.example:81/b\xC3\xBC"
  );
  TEST_CHECK(
      !openableAddress("https://good.org\xE2\x80\xAE/x") && !openableAddress("https://good.org\xC2\xA0/@evil.org")
  );
  TEST_CHECK(!openableAddress("https://ex%61mple.org/") && !openableAddress("https://ex%mple.org/"));
  // Only letters, digits, dots, hyphens and underscores are in a host, also after that: some become a slash.
  for (const auto* mark :
       {"\xEF\xBC\x8F", "\xEF\xBC\xA0", "\xEF\xBC\x9F", "\xEF\xBC\x9A", "\xE2\x84\x80", "!", "'", "&"}) {
    TEST_CHECK(!openableAddress("https://good.org" + std::string(mark) + "x.evil.org/"));
    TEST_CHECK(!openableAddress("mailto:a@good.org" + std::string(mark) + "x.evil.org"));
  }
  TEST_CHECK(!openableAddress("https://good.org@x@evil.org/") && !openableAddress("https://@@[\xEF\xBC\x8F/"));
  TEST_CHECK(same("https://a_b-c.example.org./") && same("http://u:p@127.0.0.1:80/"));
  TEST_CHECK(same("http://[fe80::1%25eth0]/") && !openableAddress("https://[\xEF\xBC\x8F.org/"));
  TEST_CHECK(
      !openableAddress("https://[80/")
      && !openableAddress("https://[fe80::1%25\xEF\xBC\x8F]/")
      && !openableAddress("https://[::1\xEF\xBC\x8F]/")
  );
  TEST_CHECK(!openableAddress("https://[::1]x.org/"));
  // Opened once more, what is shown stays what it is.
  for (const std::string target :
       {"https://a.org/\xE2\x80\xAE\\", "https://\xD0\xB0pple.com/", "mailto:first.last%40b.org",
        "mailto:o%27k@b\xC3\xBC.org", "https://a.org/a b%"}) {
    const auto shown = openableAddress(target);
    TEST_CHECK(shown && openableAddress(*shown) == shown);
  }
  std::println("link addresses: all checks passed");
  return 0;
}
