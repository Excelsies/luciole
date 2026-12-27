#pragma once

#include "incant/protocol.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace luciole::incant {
  class Document;

  // One running incant-engine, shared by every document that holds it. It is driven by the default GLib main context
  // and never blocks it: both directions are non-blocking, a full pipe leaves the rest queued until there is room, and
  // each turn of the loop moves at most `turnLimit` bytes each way. While no answer is owed nothing runs.
  //
  // The engine stops for good when the process ends, sends a frame that is malformed or too long, or answers nothing
  // for `patience` while it owes an answer; that one is killed. Then every request still waiting is answered with a
  // Failure and every document is told once. Dropping the last holder closes the process's input, which ends it; one
  // that has not ended two seconds later is killed. Main thread only.
  class Engine : public std::enable_shared_from_this<Engine> {
  public:
    using Handler = std::move_only_function<void(Reply)>;
    static constexpr std::chrono::seconds kPatience{15};
    static constexpr std::size_t kTurnLimit = std::size_t{1024} * 1024;

    // Starts the program. The error says why it could not be started.
    static std::expected<std::shared_ptr<Engine>, std::string> start(
        const std::filesystem::path& program, std::chrono::seconds patience = kPatience,
        std::size_t turnLimit = kTurnLimit
    );

    // The engine other documents already use when it runs the same program and has not stopped, else a new one.
    static std::expected<std::shared_ptr<Engine>, std::string> shared(const std::filesystem::path& program);

    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;
    Engine(Engine&&) = delete;
    Engine& operator=(Engine&&) = delete;

    bool stopped() const noexcept { return m_stopped; }
    // Why it stopped, for the log; empty while it runs.
    const std::string& reason() const noexcept { return m_reason; }
    int pid() const noexcept { return m_pid; }
    // It has answered a request, so the program is an engine.
    bool answered() const noexcept { return m_answered; }
    const std::filesystem::path& program() const noexcept { return m_program; }
    // Asks once what the engine can do, and whether it takes the request of this number: false until that is answered.
    void greet();
    bool offers(std::uint8_t operation) const noexcept { return m_operations.contains(static_cast<char>(operation)); }
    // Whether it has rules of its own to lay out a text in this language, by its name for it.
    bool formats(std::string_view language) const { return std::ranges::contains(m_formatted, language); }
    // Ends the process at once, whatever it is doing, for a holder that has nothing in it to keep. The answers still
    // owed fail from the main loop.
    void kill();
    // Bytes waiting for room in the pipe.
    std::size_t queued() const noexcept { return m_queued; }

  private:
    friend class Document;
    struct Waiting {
      std::uint32_t document = 0;
      Handler handler;
    };

    Engine() = default;
    std::uint32_t enroll(Document& document);
    void dismiss(std::uint32_t document);
    void send(std::uint32_t document, Request request, Handler handler);
    void write();
    void watchWriting(bool wanted);
    // Reads what has arrived; false when the engine stopped.
    bool read();
    // Takes every whole frame out of the bytes read.
    bool takeFrames();
    void deliver(NumberedReply reply);
    void stop(std::string reason);
    void release();
    // Runs the clock while an answer is owed, and only then.
    void watchSilence();
    void beat();

    int m_pid = 0;
    int m_input = -1;  // the engine's standard input
    int m_output = -1; // the engine's standard output
    unsigned m_reader = 0;
    unsigned m_writer = 0;
    unsigned m_clock = 0;
    std::chrono::seconds m_patience = kPatience;
    std::size_t m_turnLimit = kTurnLimit;
    std::int64_t m_silence = 0; // clock ticks without progress while an answer is owed
    std::filesystem::path m_program;

    std::deque<std::string> m_outgoing;
    std::size_t m_sent = 0; // of the first string
    std::size_t m_queued = 0;
    std::string m_incoming;

    std::uint32_t m_lastRequest = 0;
    std::uint32_t m_lastDocument = 0;
    std::unordered_map<std::uint32_t, Waiting> m_waiting;
    std::unordered_map<std::uint32_t, Document*> m_documents;
    bool m_stopped = false;
    bool m_answered = false;
    bool m_greeted = false;
    std::string m_operations;             // their numbers, one a byte
    std::vector<std::string> m_formatted; // the names of the languages it can lay out
    bool m_killed = false;                // by kill()
    std::string m_reason;
  };

  // One document of an engine. Destroying it closes the document there and drops the answers still owed to it.
  class Document {
  public:
    explicit Document(std::shared_ptr<Engine> engine);
    ~Document();
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
    Document(Document&&) = delete;
    Document& operator=(Document&&) = delete;

    // The handler gets the answer from the main loop, never from inside this call; a stopped engine answers with a
    // Failure. Requests are answered in the order they were sent.
    void send(Request request, Engine::Handler handler);
    bool stopped() const noexcept { return m_engine->stopped(); }
    const Engine& engine() const noexcept { return *m_engine; }
    Engine& engine() noexcept { return *m_engine; }
    // What a request to another document of the same engine names this one by.
    std::uint32_t number() const noexcept { return m_number; }

    // Rows the engine sent by itself, once colors that were a guess are known.
    std::function<void(Rows)> onRows;
    // The engine stopped; called once, after the requests still waiting were answered with a Failure.
    std::function<void()> onStopped;

  private:
    std::shared_ptr<Engine> m_engine;
    std::uint32_t m_number = 0;
  };
} // namespace luciole::incant
