#include "formats/document_word_parts.h"

#include "formats/xml_reader.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <utility>

namespace luciole::formats::word {
  namespace {

    std::string_view value(const XmlEvent& event) {
      return attributeValueByLocalName(event.attributes, "val").value_or("");
    }

    NumberFormat numberFormatOf(std::string_view format) {
      if (format == "lowerLetter") {
        return NumberFormat::LowerLetter;
      }
      if (format == "upperLetter") {
        return NumberFormat::UpperLetter;
      }
      if (format == "lowerRoman") {
        return NumberFormat::LowerRoman;
      }
      return format == "upperRoman" ? NumberFormat::UpperRoman : NumberFormat::Decimal;
    }

    std::optional<std::int64_t> parseInteger(std::string_view text) {
      std::int64_t out = 0;
      const auto [end, status] = std::from_chars(text.data(), text.data() + text.size(), out);
      if (text.empty() || status != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
      }
      return out;
    }

    // "heading 3" and "Heading3" give 3; Title gives 1 and Subtitle 2; levels past 6 are 6.
    std::optional<std::uint8_t> headingFromName(std::string_view name) {
      std::string folded;
      for (const char c : name) {
        if (c != ' ' && folded.size() < 32) {
          folded += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
      }
      if (folded == "title") {
        return 1;
      }
      if (folded == "subtitle") {
        return 2;
      }
      constexpr std::string_view kHeading = "heading";
      if (folded.starts_with(kHeading)
          && folded.size() == kHeading.size() + 1
          && folded.back() >= '1'
          && folded.back() <= '9') {
        return static_cast<std::uint8_t>(std::min(folded.back() - '0', 6));
      }
      return std::nullopt;
    }
  } // namespace

  std::expected<Styles, DocumentError> Styles::read(std::string_view xml, const DocumentLimits& limits) {
    Styles styles;
    std::optional<std::size_t> styleDepth;
    std::string id;
    Info info;
    const auto done = visitDocumentXml(xml, limits.xml, [&](const XmlEvent& event, std::size_t depth) {
      if (event.kind == XmlEventKind::EndElement) {
        if (styleDepth == depth) {
          styleDepth.reset();
          if (styles.m_styles.size() < limits.maxStyles) {
            styles.m_styles.insert_or_assign(std::move(id), std::move(info));
          } else {
            styles.m_capped = true;
          }
        }
        return true;
      }
      if (event.kind != XmlEventKind::StartElement) {
        return true;
      }
      const auto local = localName(event.name);
      if (!styleDepth) {
        if (local == "style") {
          styleDepth = depth;
          id = std::string(attributeValueByLocalName(event.attributes, "styleId").value_or(""));
          info = {};
        }
      } else if (local == "name") {
        info.name = value(event);
      } else if (local == "basedOn") {
        info.basedOn = value(event);
      } else if (local == "outlineLvl") {
        const auto level = parseInteger(value(event));
        info.outline = level && *level >= 0 && *level <= kBodyOutline ? static_cast<int>(*level) : -1;
      } else if (local == "numId") {
        info.numId = value(event);
      } else if (local == "ilvl") {
        const auto level = parseInteger(value(event));
        info.level = level && *level >= 0 ? static_cast<int>(std::min<std::int64_t>(*level, 1000)) : -1;
      }
      return true;
    });
    if (!done) {
      return std::unexpected(done.error());
    }
    return styles;
  }

  ParagraphStyle Styles::resolve(std::string_view styleId) const {
    ParagraphStyle out;
    bool headingKnown = false;
    bool listKnown = false;
    std::string_view current = styleId;
    // Each pass moves to the style this one is based on; the bound ends a style that is its own ancestor.
    for (std::size_t step = 0; step < kMaxBasedOn; ++step) {
      const auto found = m_styles.find(current);
      if (found == m_styles.end()) {
        if (step == 0) {
          out.heading = headingFromName(current).value_or(0);
        }
        break;
      }
      const Info& info = found->second;
      if (!headingKnown) {
        if (info.outline >= 0) {
          out.heading = outlineHeading(info.outline);
          headingKnown = true;
        } else if (const auto level = headingFromName(info.name.empty() ? current : info.name)) {
          out.heading = *level;
          headingKnown = true;
        }
      }
      if (!listKnown && !info.numId.empty()) {
        out.numId = info.numId;
        out.level = static_cast<std::size_t>(std::max(info.level, 0));
        listKnown = true;
      }
      if (info.basedOn.empty()) {
        break;
      }
      current = info.basedOn;
    }
    return out;
  }

  std::expected<Numbering, DocumentError> Numbering::read(std::string_view xml, const DocumentLimits& limits) {
    Numbering numbering;
    std::optional<std::size_t> abstractDepth;
    std::optional<std::size_t> levelDepth;
    std::optional<std::size_t> numDepth;
    std::optional<std::size_t> overrideDepth;
    std::size_t overrideLevel = 0;
    bool overrideValid = false;
    std::string abstractId;
    std::string numId;
    std::size_t level = 0;
    bool levelValid = false;
    Abstract abstract;
    List list;
    const auto entries = [&numbering] { return numbering.m_abstracts.size() + numbering.m_lists.size(); };
    const auto done = visitDocumentXml(xml, limits.xml, [&](const XmlEvent& event, std::size_t depth) {
      if (event.kind == XmlEventKind::EndElement) {
        if (overrideDepth == depth) {
          overrideDepth.reset();
        } else if (levelDepth == depth) {
          levelDepth.reset();
        } else if (abstractDepth == depth) {
          abstractDepth.reset();
          if (entries() < limits.maxStyles) {
            numbering.m_abstracts.insert_or_assign(std::move(abstractId), std::move(abstract));
          } else {
            numbering.m_capped = true;
          }
        } else if (numDepth == depth) {
          numDepth.reset();
          if (entries() < limits.maxStyles) {
            numbering.m_lists.insert_or_assign(std::move(numId), std::move(list));
          } else {
            numbering.m_capped = true;
          }
        }
        return true;
      }
      if (event.kind != XmlEventKind::StartElement) {
        return true;
      }
      const auto local = localName(event.name);
      if (!abstractDepth && !numDepth) {
        if (local == "abstractNum") {
          abstractDepth = depth;
          abstractId = std::string(attributeValueByLocalName(event.attributes, "abstractNumId").value_or(""));
          abstract = {};
        } else if (local == "num") {
          numDepth = depth;
          numId = std::string(attributeValueByLocalName(event.attributes, "numId").value_or(""));
          list = {};
        }
      } else if (abstractDepth && !levelDepth) {
        if (local == "lvl") {
          const auto index = parseInteger(attributeValueByLocalName(event.attributes, "ilvl").value_or(""));
          levelValid = index && *index >= 0 && std::cmp_less(*index, kLevels);
          level = levelValid ? static_cast<std::size_t>(*index) : 0;
          levelDepth = depth;
        }
      } else if (abstractDepth && levelValid) {
        if (local == "numFmt") {
          const auto format = value(event);
          Level& defined = abstract.levels[level];
          defined.kind = format == "bullet" ? Kind::Bullet : (format == "none" ? Kind::None : Kind::Number);
          defined.format = numberFormatOf(format);
        } else if (local == "start") {
          const auto start = parseInteger(value(event));
          abstract.levels[level].start = start ? std::clamp<std::int64_t>(*start, 0, kMaxListStart) : 1;
        }
      } else if (numDepth && local == "abstractNumId") {
        list.abstractId = value(event);
      } else if (numDepth && !overrideDepth && local == "lvlOverride") {
        overrideDepth = depth;
        const auto index = parseInteger(attributeValueByLocalName(event.attributes, "ilvl").value_or(""));
        overrideValid = index && *index >= 0 && std::cmp_less(*index, kLevels);
        overrideLevel = overrideValid ? static_cast<std::size_t>(*index) : 0;
      } else if (overrideDepth && overrideValid && local == "startOverride") {
        const auto start = parseInteger(value(event));
        list.restart[overrideLevel] = start ? std::clamp<std::int64_t>(*start, 0, kMaxListStart) : 1;
      }
      return true;
    });
    if (!done) {
      return std::unexpected(done.error());
    }
    return numbering;
  }

  std::optional<std::string> Numbering::nextMarker(std::string_view numId, std::size_t level) {
    const auto list = m_lists.find(numId);
    if (list == m_lists.end() || level >= kLevels) {
      return std::nullopt;
    }
    const auto found = m_abstracts.find(list->second.abstractId);
    if (found == m_abstracts.end()) {
      return std::string(kBullet); // no abstract list says otherwise
    }
    Abstract& abstract = found->second;
    const Level format = abstract.levels[level];
    auto& restart = list->second.restart[level];
    auto& counts = abstract.counts;
    if (restart) {
      counts[level] = *restart;
      restart.reset();
    } else {
      counts[level] = counts[level] < 0 ? format.start : std::min(counts[level] + 1, kMaxListStart);
    }
    std::fill(counts.begin() + static_cast<std::ptrdiff_t>(level) + 1, counts.end(), -1);
    switch (format.kind) {
    case Kind::Bullet:
      return std::string(kBullet);
    case Kind::None:
      return std::string{};
    case Kind::Number:
      break;
    }
    return numberMarker(format.format, counts[level], LetterCount::Repeated);
  }
} // namespace luciole::formats::word
