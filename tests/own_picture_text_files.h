#pragma once

#include "own_picture_table.h"

// Small valid files of the formats whose header is text, as functions of the numbers in it, for the boundary table.
namespace luciole::test::own::table {
  inline Bytes bytesOf(std::string_view text) { return {text.begin(), text.end()}; }

  inline Text pam() {
    return {
        "pam",
        "image/x-portable-arbitrarymap",
        {"width", "height", "depth", "maxval"},
        {2, 2, 3, 255},
        [](const std::vector<long long>& n) {
          Bytes out = bytesOf(
              std::format(
                  "P7\nWIDTH {}\nHEIGHT {}\nDEPTH {}\nMAXVAL {}\nTUPLTYPE RGB\nENDHDR\n", n[0], n[1], n[2], n[3]
              )
          );
          fill(out, 24);
          return out;
        }
    };
  }

  inline Text pfm() {
    return {"pfm", "image/x-pfm", {"width", "height", "scale"}, {2, 2, -1}, [](const std::vector<long long>& n) {
              Bytes out = bytesOf(std::format("PF\n{} {}\n{}.0\n", n[0], n[1], n[2]));
              fill(out, 48, 0x20);
              return out;
            }};
  }

  inline Text xbm() {
    return {
        "xbm",
        "image/x-xbitmap",
        {"width", "height", "first", "second"},
        {8, 2, 0x01, 0x80},
        [](const std::vector<long long>& n) {
          return bytesOf(
              std::format(
                  "#define t_width {}\n#define t_height {}\nstatic unsigned char t_bits[] = {{\n 0x{:x}, {} }};\n",
                  n[0], n[1], n[2], n[3]
              )
          );
        }
    };
  }

  // The numbers are BITPIX, NAXIS, NAXIS1, NAXIS2 and NAXIS3.
  inline Text fits() {
    return {
        "fits",
        "image/fits",
        {"bitpix", "naxis", "naxis1", "naxis2", "naxis3"},
        {16, 2, 2, 2, 1},
        [](const std::vector<long long>& n) {
          std::string header;
          const auto card = [&](std::string_view keyword, std::string_view value) {
            std::string text = std::format("{:<8}= {:>20}", keyword, value);
            header += text + std::string(80 - text.size(), ' ');
          };
          header += std::format("{:<8}= {:>20}", "SIMPLE", "T");
          header += std::string(80 - 30, ' ');
          card("BITPIX", std::to_string(n[0]));
          card("NAXIS", std::to_string(n[1]));
          card("NAXIS1", std::to_string(n[2]));
          card("NAXIS2", std::to_string(n[3]));
          card("NAXIS3", std::to_string(n[4]));
          header += "END" + std::string(77, ' ');
          header.resize(2880, ' ');
          Bytes out = bytesOf(header);
          fill(out, 64);
          out.resize(2880 * 2, 0);
          return out;
        }
    };
  }

  // A FITS file of 2 by 2 with the two scaling cards written as given and the samples as doubles.
  inline Bytes fitsDoubles(std::string_view scale, std::string_view zero, const std::array<double, 4>& samples) {
    std::string header;
    const auto card = [&](std::string_view keyword, std::string_view value) {
      std::string text = std::format("{:<8}= {:>20}", keyword, value);
      header += text + std::string(80 - text.size(), ' ');
    };
    card("SIMPLE", "T");
    card("BITPIX", "-64");
    card("NAXIS", "2");
    card("NAXIS1", "2");
    card("NAXIS2", "2");
    card("BSCALE", scale);
    card("BZERO", zero);
    header += "END" + std::string(77, ' ');
    header.resize(2880, ' ');
    Bytes out = bytesOf(header);
    for (const auto sample : samples) {
      std::uint64_t bits = 0;
      std::memcpy(&bits, &sample, sizeof bits);
      for (int shift = 56; shift >= 0; shift -= 8) {
        out.push_back(static_cast<std::uint8_t>(bits >> shift));
      }
    }
    out.resize(2880 * 2, 0);
    return out;
  }
} // namespace luciole::test::own::table
