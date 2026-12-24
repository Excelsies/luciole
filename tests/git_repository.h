#pragma once

#include "test_check.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Real repositories in a temporary folder, made with the git program and apart from the settings of whoever runs the
// test.
namespace luciole::test {
  inline bool haveGit() {
    const std::unique_ptr<gchar, decltype(&g_free)> found(g_find_program_in_path("git"), &g_free);
    return found != nullptr;
  }

  // Git's settings are those of the test alone, for this process and all it starts. Call it before any thread runs.
  inline void isolateGit() {
    TEST_CHECK(::setenv("GIT_CONFIG_GLOBAL", "/dev/null", 1) == 0);
    TEST_CHECK(::setenv("GIT_CONFIG_NOSYSTEM", "1", 1) == 0);
  }

  inline void writeFile(const std::filesystem::path& path, std::string_view text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    TEST_CHECK(out.good());
  }

  inline std::string readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  struct Repository {
    std::filesystem::path folder;

    explicit Repository(std::filesystem::path at, std::initializer_list<std::string> more = {})
        : folder(std::move(at)) {
      std::filesystem::create_directories(folder);
      std::vector<std::string> arguments{"init", "-q", "-b", "main"};
      arguments.insert(arguments.end(), more);
      git(arguments);
      git({"config", "user.name", "Test"});
      git({"config", "user.email", "test@example.invalid"});
      git({"config", "commit.gpgSign", "false"});
    }

    // Runs git in the folder; the test fails when git does. Gives its output.
    std::string git(const std::vector<std::string>& arguments) const { return gitIn(folder, arguments); }

    static std::string gitIn(const std::filesystem::path& where, const std::vector<std::string>& arguments) {
      std::vector<std::string> words{"git", "-c", "protocol.file.allow=always"};
      words.insert(words.end(), arguments.begin(), arguments.end());
      std::vector<gchar*> argv;
      argv.reserve(words.size() + 1);
      for (auto& word : words) {
        argv.push_back(word.data());
      }
      argv.push_back(nullptr);
      gchar* out = nullptr;
      gchar* complaint = nullptr;
      int status = 0;
      GError* error = nullptr;
      const bool ran = g_spawn_sync(
                           where.c_str(), argv.data(), nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, &out, &complaint,
                           &status, &error
                       )
          != FALSE;
      std::string text = out != nullptr ? out : "";
      if (!ran || status != 0) {
        g_printerr("git %s: %s\n", arguments.front().c_str(), complaint != nullptr ? complaint : "not started");
      }
      g_free(out);
      g_free(complaint);
      TEST_CHECK(ran && status == 0);
      return text;
    }

    void write(const std::filesystem::path& name, std::string_view text) const { writeFile(folder / name, text); }
    void commit() const {
      git({"add", "-A"});
      git({"commit", "-q", "--allow-empty", "-m", "state"});
    }
  };
} // namespace luciole::test
