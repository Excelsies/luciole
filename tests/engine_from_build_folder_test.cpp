#include "incant/engine.h"
#include "incant/engine_path.h"
#include "test_check.h"

#include <cstdlib>
#include <print>

// A build folder has its own engine: programs in it and in its tests folder find it without INCANT_ENGINE.
int main() {
  namespace incant = luciole::incant;
  TEST_CHECK(::unsetenv("INCANT_ENGINE") == 0);
  auto places = incant::EnginePlaces::fromProcess();
  places.libexec.clear(); // an installed engine does not count here
  const auto forTests = incant::findEngine(places);
  TEST_CHECK(forTests == places.beside / "incant-engine");
  TEST_CHECK(incant::Engine::start(*forTests).has_value());

  places.beside = places.beside.parent_path(); // where luciole itself is built
  TEST_CHECK(incant::findEngine(places) == places.beside / "incant-engine");

  TEST_CHECK(::setenv("INCANT_ENGINE", "/bin/true", 1) == 0);
  TEST_CHECK(incant::findEngine(incant::EnginePlaces::fromProcess()) == "/bin/true");
  std::println("engine-from-build-folder: all checks passed");
  return 0;
}
