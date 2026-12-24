#pragma once

#include "test_check.h"

#include <gio/gio.h>
#include <string_view>

namespace luciole::test {
  // Makes GIO write mailto:a@b.org as mailto:///a@b.org in this process, as it does on a desktop with GVfs. Nothing is
  // left of that when no mail address goes through a GFile.
  inline void writeMailAsGvfsDoes() {
    const auto file = [](GVfs*, const char* uri, gpointer) -> GFile* {
      constexpr std::string_view kScheme = "mailto:";
      const auto rest = std::string_view(uri).substr(kScheme.size());
      if (rest.starts_with("///")) {
        return nullptr; // as GIO itself has it
      }
      return g_file_new_for_uri((std::string(kScheme) + "///" + std::string(rest)).c_str());
    };
    TEST_CHECK(
        g_vfs_register_uri_scheme(g_vfs_get_default(), "mailto", file, nullptr, nullptr, nullptr, nullptr, nullptr)
    );
    GFile* const mail = g_file_new_for_uri("mailto:keeper@example.org");
    char* const written = g_file_get_uri(mail);
    TEST_CHECK(std::string_view(written) == "mailto:///keeper@example.org");
    g_free(written);
    g_object_unref(mail);
  }
} // namespace luciole::test
