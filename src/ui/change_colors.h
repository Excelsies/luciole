#pragma once

#include "ui/palette.h"

// The colors that say what happened to text. The palette names one for what is wrong, which removed text takes, and
// none for the others: these are the accents told apart best.
namespace luciole {
  ColorRole addedRole();
  ColorRole changedRole();
  // Between what is wrong and the rest.
  Color warningColor();
} // namespace luciole
