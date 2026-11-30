#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// PDF files written by hand for tests: pages of chosen sizes in points, each filled with one flat color that tells the
// pages apart, and a few files that no reader opens.
namespace luciole::test::pdf {
  struct Page {
    int width;
    int height;
    std::array<int, 3> rgb; // 0 to 255
  };

  // A PDF whose page n is the n-th of `pages`.
  inline std::string document(const std::vector<Page>& pages) {
    std::vector<std::size_t> offsets;
    std::string out = "%PDF-1.4\n";
    const auto object = [&](std::size_t number, const std::string& body) {
      offsets.push_back(out.size());
      out += std::format("{} 0 obj\n{}\nendobj\n", number, body);
    };
    std::string kids;
    for (std::size_t i = 0; i < pages.size(); ++i) {
      kids += std::format("{} 0 R ", 3 + (2 * i));
    }
    object(1, "<< /Type /Catalog /Pages 2 0 R >>");
    object(2, std::format("<< /Type /Pages /Kids [{}] /Count {} >>", kids, pages.size()));
    for (std::size_t i = 0; i < pages.size(); ++i) {
      const auto& page = pages[i];
      const std::string content = std::format(
          "{:.3f} {:.3f} {:.3f} rg 0 0 {} {} re f", page.rgb[0] / 255.0, page.rgb[1] / 255.0, page.rgb[2] / 255.0,
          page.width, page.height
      );
      object(
          3 + (2 * i),
          std::format(
              "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {} {}] /Contents {} 0 R >>", page.width, page.height,
              4 + (2 * i)
          )
      );
      object(4 + (2 * i), std::format("<< /Length {} >>\nstream\n{}\nendstream", content.size(), content));
    }
    const std::size_t table = out.size();
    out += std::format("xref\n0 {}\n0000000000 65535 f \n", offsets.size() + 1);
    for (const auto offset : offsets) {
      out += std::format("{:010} 00000 n \n", offset);
    }
    out += std::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n", offsets.size() + 1, table);
    return out;
  }

  // `count` pages of A4, the n-th filled with a shade that grows with n.
  inline std::string plain(std::size_t count) {
    std::vector<Page> pages;
    for (std::size_t i = 0; i < count; ++i) {
      pages.push_back({.width = 595, .height = 842, .rgb = {static_cast<int>(i % 200) + 40, 90, 160}});
    }
    return document(pages);
  }

  // `count` A4 pages of fine black lines on white: a vertical hairline every 7 points, a horizontal one every 11, a
  // thick diagonal, so any crop of one has edges to compare.
  inline std::string ruled(std::size_t count = 1) {
    std::string content = "1 1 1 rg 0 0 595 842 re f 0 0 0 RG 0.5 w ";
    for (int x = 3; x < 595; x += 7) {
      content += std::format("{} 0 m {} 842 l S ", x, x);
    }
    for (int y = 5; y < 842; y += 11) {
      content += std::format("0 {} m 595 {} l S ", y, y);
    }
    content += "6 w 0 0 m 595 842 l S";
    std::vector<std::size_t> offsets;
    std::string out = "%PDF-1.4\n";
    const auto object = [&](std::size_t number, const std::string& body) {
      offsets.push_back(out.size());
      out += std::format("{} 0 obj\n{}\nendobj\n", number, body);
    };
    std::string kids;
    for (std::size_t i = 0; i < count; ++i) {
      kids += std::format("{} 0 R ", 4 + i);
    }
    object(1, "<< /Type /Catalog /Pages 2 0 R >>");
    object(2, std::format("<< /Type /Pages /Kids [{}] /Count {} >>", kids, count));
    object(3, std::format("<< /Length {} >>\nstream\n{}\nendstream", content.size(), content));
    for (std::size_t i = 0; i < count; ++i) {
      object(4 + i, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Contents 3 0 R >>");
    }
    const std::size_t table = out.size();
    out += std::format("xref\n0 {}\n0000000000 65535 f \n", offsets.size() + 1);
    for (const auto offset : offsets) {
      out += std::format("{:010} 00000 n \n", offset);
    }
    out += std::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n", offsets.size() + 1, table);
    return out;
  }

  // One square page of `side` points drawn with `shapes` small filled curves of pseudo-random colors and places: a
  // page that takes the renderer seconds, more at a larger size.
  inline std::string busy(int side, int shapes) {
    std::string content;
    std::uint64_t state = 12345;
    const auto next = [&](double span) {
      state = (state * 6364136223846793005ULL) + 1442695040888963407ULL;
      return static_cast<double>(state >> 33) / static_cast<double>(1ULL << 31) * span;
    };
    for (int i = 0; i < shapes; ++i) {
      const double x = next(side);
      const double y = next(side);
      content += std::format(
          "{:.2f} {:.2f} {:.2f} rg {:.1f} {:.1f} m {:.1f} {:.1f} {:.1f} {:.1f} {:.1f} {:.1f} c f\n", next(1), next(1),
          next(1), x, y, x + next(600) - 300, y + next(600) - 300, x + next(600) - 300, y + next(600) - 300,
          x + next(600) - 300, y + next(600) - 300
      );
    }
    std::string out = "%PDF-1.4\n";
    std::vector<std::size_t> offsets;
    const auto object = [&](std::size_t number, const std::string& body) {
      offsets.push_back(out.size());
      out += std::format("{} 0 obj\n{}\nendobj\n", number, body);
    };
    object(1, "<< /Type /Catalog /Pages 2 0 R >>");
    object(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    object(3, std::format("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 {0} {0}] /Contents 4 0 R >>", side));
    object(4, std::format("<< /Length {} >>\nstream\n{}\nendstream", content.size(), content));
    const std::size_t table = out.size();
    out += std::format("xref\n0 {}\n0000000000 65535 f \n", offsets.size() + 1);
    for (const auto offset : offsets) {
      out += std::format("{:010} 00000 n \n", offset);
    }
    out += std::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n", offsets.size() + 1, table);
    return out;
  }

  // The first half of a good file: its tail, with the cross reference table, is missing.
  inline std::string damaged() { return document({{.width = 200, .height = 200, .rgb = {1, 2, 3}}}).substr(0, 150); }

  inline std::string unhex(std::string_view hex) {
    std::string bytes;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
      bytes.push_back(static_cast<char>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
    }
    return bytes;
  }

  // One red 200 by 200 point page, RC4 encrypted (40 bit) with the user password "user": it opens with that password
  // and with no other.
  inline std::string locked() {
    return unhex(
        "255044462d312e340a312030206f626a0a3c3c202f54797065202f436174616c6f67202f506167657320322030205220"
        "3e3e0a656e646f626a0a322030206f626a0a3c3c202f54797065202f5061676573202f4b696473205b33203020525d20"
        "2f436f756e742031203e3e0a656e646f626a0a332030206f626a0a3c3c202f54797065202f50616765202f506172656e"
        "74203220302052202f4d65646961426f78205b30203020323030203230305d202f436f6e74656e747320342030205220"
        "3e3e0a656e646f626a0a342030206f626a0a3c3c202f4c656e677468203235203e3e0a73747265616d0a911da6f7411a"
        "8590d24e239ece620b9340de721b30fcdc3d050a656e6473747265616d0a656e646f626a0a352030206f626a0a3c3c20"
        "2f46696c746572202f5374616e64617264202f562031202f522032202f4f203c39346538303934343139363632613737"
        "343434326662303732653364396631396539643133306563303961346430303631653738666539323066376162363266"
        "3e202f55203c353661333964653538663836666134353636343264623136373463333036306633323761346530333832"
        "373538343339393764636366643538656137393030653e202f50202d34203e3e0a656e646f626a0a787265660a302036"
        "0a303030303030303030302036353533352066200a30303030303030303039203030303030206e200a30303030303030"
        "303538203030303030206e200a30303030303030313135203030303030206e200a303030303030303230322030303030"
        "30206e200a30303030303030323737203030303030206e200a747261696c65720a3c3c202f53697a652036202f526f6f"
        "74203120302052202f456e6372797074203520302052202f4944205b3c30303031303230333034303530363037303830"
        "393061306230633064306530663e203c3030303130323033303430353036303730383039306130623063306430653066"
        "3e5d203e3e0a7374617274787265660a3437320a2525454f460a"
    );
  }

  // The same page, encrypted the same way, whose user password is empty: it opens and renders like any file, and
  // pdfinfo says Encrypted: yes.
  inline std::string ownerLocked() {
    return unhex(
        "255044462d312e340a312030206f626a0a3c3c202f54797065202f436174616c6f67202f506167657320322030205220"
        "3e3e0a656e646f626a0a322030206f626a0a3c3c202f54797065202f5061676573202f4b696473205b33203020525d20"
        "2f436f756e742031203e3e0a656e646f626a0a332030206f626a0a3c3c202f54797065202f50616765202f506172656e"
        "74203220302052202f4d65646961426f78205b30203020323030203230305d202f436f6e74656e747320342030205220"
        "3e3e0a656e646f626a0a342030206f626a0a3c3c202f4c656e677468203235203e3e0a73747265616d0a944513971595"
        "0d439f93a253197f7ac48439b3f6a296b7bdfa0a656e6473747265616d0a656e646f626a0a352030206f626a0a3c3c20"
        "2f46696c746572202f5374616e64617264202f562031202f522032202f4f203c63393234323236383766616365653638"
        "366533373366313062356337643034373338303533313532663765326565333065313163363965633434323537366162"
        "3e202f55203c313937393466396435306562633931383266386137326262323032373435303132373266653262656538"
        "626265323139643938636239333630626132366265313e202f50202d34203e3e0a656e646f626a0a787265660a302036"
        "0a303030303030303030302036353533352066200a30303030303030303039203030303030206e200a30303030303030"
        "303538203030303030206e200a30303030303030313135203030303030206e200a303030303030303230322030303030"
        "30206e200a30303030303030323737203030303030206e200a747261696c65720a3c3c202f53697a652036202f526f6f"
        "74203120302052202f456e6372797074203520302052202f4944205b3c30303031303230333034303530363037303830"
        "393061306230633064306530663e203c3030303130323033303430353036303730383039306130623063306430653066"
        "3e5d203e3e0a7374617274787265660a3437320a2525454f460a"
    );
  }

  // One A4 page holding a picture of random bytes, `width` by `height` pixels, uncompressed: the page's PNG is
  // about as large as the picture.
  inline std::string noisy(int width, int height) {
    std::string pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3, '\0');
    std::uint32_t state = 12345;
    for (auto& byte : pixels) {
      state = (state * 1664525U) + 1013904223U;
      byte = static_cast<char>(state >> 24U);
    }
    std::vector<std::size_t> offsets;
    std::string out = "%PDF-1.4\n";
    const auto object = [&](std::size_t number, const std::string& body) {
      offsets.push_back(out.size());
      out += std::format("{} 0 obj\n{}\nendobj\n", number, body);
    };
    const std::string content = "q 595 0 0 842 0 0 cm /Im0 Do Q";
    object(1, "<< /Type /Catalog /Pages 2 0 R >>");
    object(2, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>");
    object(
        3,
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 595 842] /Contents 4 0 R "
        "/Resources << /XObject << /Im0 5 0 R >> >> >>"
    );
    object(4, std::format("<< /Length {} >>\nstream\n{}\nendstream", content.size(), content));
    object(
        5,
        std::format(
            "<< /Type /XObject /Subtype /Image /Width {} /Height {} /ColorSpace /DeviceRGB /BitsPerComponent 8 "
            "/Length {} >>\nstream\n",
            width, height, pixels.size()
        )
            + pixels
            + "\nendstream"
    );
    const std::size_t table = out.size();
    out += std::format("xref\n0 {}\n0000000000 65535 f \n", offsets.size() + 1);
    for (const auto offset : offsets) {
      out += std::format("{:010} 00000 n \n", offset);
    }
    out += std::format("trailer\n<< /Size {} /Root 1 0 R >>\nstartxref\n{}\n%%EOF\n", offsets.size() + 1, table);
    return out;
  }
} // namespace luciole::test::pdf
