#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace luciole {
  // The visual a sound preview shows while it plays.
  enum class AudioVisualKind : std::uint8_t {
    CosmicPeanut,
    Pulsar,
    Bars,
    Orbit,
    Halo,
    Radar,
    Eclipse,
    DarkSun,
    Stargate
  };
  inline constexpr std::size_t kAudioVisualCount = 9;
  inline constexpr std::array<AudioVisualKind, kAudioVisualCount> kAudioVisualKinds{
      AudioVisualKind::CosmicPeanut, AudioVisualKind::Pulsar,  AudioVisualKind::Bars,
      AudioVisualKind::Orbit,        AudioVisualKind::Halo,    AudioVisualKind::Radar,
      AudioVisualKind::Eclipse,      AudioVisualKind::DarkSun, AudioVisualKind::Stargate,
  };
  // The catalog key of the name shown to the user, in kind order.
  inline constexpr std::array<std::string_view, kAudioVisualCount> kAudioVisualLabelKeys{
      "model.audio-visual-kind.cosmic-peanut", "model.audio-visual-kind.pulsar",   "model.audio-visual-kind.bars",
      "model.audio-visual-kind.orbit",         "model.audio-visual-kind.halo",     "model.audio-visual-kind.radar",
      "model.audio-visual-kind.eclipse",       "model.audio-visual-kind.dark-sun", "model.audio-visual-kind.stargate"
  };
  // The word in the settings file, in kind order.
  inline constexpr std::array<std::string_view, kAudioVisualCount> kAudioVisualNames{
      "cosmic-peanut", "pulsar", "bars", "orbit", "halo", "radar", "eclipse", "dark-sun", "stargate"
  };
  // Empty for a value outside the enum.
  constexpr std::string_view audioVisualLabelKey(AudioVisualKind kind) {
    const auto index = static_cast<std::size_t>(kind);
    return index < kAudioVisualLabelKeys.size() ? kAudioVisualLabelKeys[index] : std::string_view{};
  }
  constexpr std::string_view audioVisualName(AudioVisualKind kind) {
    const auto index = static_cast<std::size_t>(kind);
    return index < kAudioVisualNames.size() ? kAudioVisualNames[index] : std::string_view{};
  }
  // The kind whose settings word is exactly `name`; none for any other text.
  constexpr std::optional<AudioVisualKind> audioVisualFromName(std::string_view name) {
    for (const auto kind : kAudioVisualKinds) {
      if (audioVisualName(kind) == name) {
        return kind;
      }
    }
    return std::nullopt;
  }
} // namespace luciole
