#include "media/media_probe.h"

// The probe of a build without GStreamer: nothing is read and no callback runs.
struct luciole::MediaFactsProbe::Read {};

luciole::MediaFactsProbe::MediaFactsProbe() = default;

luciole::MediaFactsProbe::~MediaFactsProbe() = default;

bool luciole::MediaFactsProbe::available() noexcept { return false; }

bool luciole::MediaFactsProbe::readsPending() noexcept { return false; }

// NOLINTBEGIN(performance-unnecessary-value-param): the header's signature; no callback runs in this build.
void luciole::MediaFactsProbe::start(
    const std::string& /*path*/, std::function<void(std::optional<MediaFacts>)> /*done*/,
    std::chrono::milliseconds /*limit*/
) {}
// NOLINTEND(performance-unnecessary-value-param)

void luciole::MediaFactsProbe::cancel() {}

bool luciole::MediaFactsProbe::busy() const noexcept { return false; }

bool luciole::MediaFactsProbe::timedOut() const noexcept { return false; }
