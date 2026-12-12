#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace luciole {
  // The families the Settings page groups archive containers under.
  enum class ArchiveFamily : std::uint8_t {
    Java,
    Android,
    OfficeOpenXml,
    OpenDocument,
    Books,
    Packages,
    Graphics,
    Games
  };
  inline constexpr std::size_t kArchiveFamilyCount = 8;

  // The archive format a container really is.
  enum class ArchiveContainerFormat : std::uint8_t { Zip, Tar, TarGzip, SevenZip, Rar };

  // A file type that is an archive under another name and is normally opened by an application.
  struct ArchiveContainerType {
    std::string_view name;     // the suffix without the dot, in lower case; also its spelling in settings.toml
    std::string_view labelKey; // the catalog key of the name the Settings page shows
    ArchiveFamily family;
    ArchiveContainerFormat format;
    std::string_view mime; // the type of its own the system reports for it; empty when the table carries none
    // The system reports it as a plain archive, so it opens in the archive browser until switched off.
    bool browsesByDefault = false;
  };

  namespace archive_container_table {
    using enum ArchiveFamily;
    using enum ArchiveContainerFormat;
    inline constexpr auto kArchiveContainerTypes = std::to_array<ArchiveContainerType>({
        {"jar", "archive.container-type.jar", Java, Zip, "application/java-archive"},
        {"war", "archive.container-type.war", Java, Zip, ""},
        {"ear", "archive.container-type.ear", Java, Zip, "", true},
        {"aar", "archive.container-type.aar", Java, Zip, "", true},
        {"apk", "archive.container-type.apk", Android, Zip, "application/vnd.android.package-archive"},
        {"aab", "archive.container-type.aab", Android, Zip, "application/vnd.android.app-bundle"},
        {"apks", "archive.container-type.apks", Android, Zip, "", true},
        {"xapk", "archive.container-type.xapk", Android, Zip, "", true},
        {"docx", "archive.container-type.docx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
        {"docm", "archive.container-type.docm", OfficeOpenXml, Zip, "application/vnd.ms-word.document.macroEnabled.12"},
        {"dotx", "archive.container-type.dotx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.wordprocessingml.template"},
        {"dotm", "archive.container-type.dotm", OfficeOpenXml, Zip, "application/vnd.ms-word.template.macroEnabled.12"},
        {"xlsx", "archive.container-type.xlsx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
        {"xlsm", "archive.container-type.xlsm", OfficeOpenXml, Zip, "application/vnd.ms-excel.sheet.macroEnabled.12"},
        {"xltx", "archive.container-type.xltx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.spreadsheetml.template"},
        {"xltm", "archive.container-type.xltm", OfficeOpenXml, Zip,
         "application/vnd.ms-excel.template.macroEnabled.12"},
        {"pptx", "archive.container-type.pptx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
        {"pptm", "archive.container-type.pptm", OfficeOpenXml, Zip,
         "application/vnd.ms-powerpoint.presentation.macroEnabled.12"},
        {"potx", "archive.container-type.potx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.presentationml.template"},
        {"potm", "archive.container-type.potm", OfficeOpenXml, Zip,
         "application/vnd.ms-powerpoint.template.macroEnabled.12"},
        {"ppsx", "archive.container-type.ppsx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.presentationml.slideshow"},
        {"odt", "archive.container-type.odt", OpenDocument, Zip, "application/vnd.oasis.opendocument.text"},
        {"ott", "archive.container-type.ott", OpenDocument, Zip, "application/vnd.oasis.opendocument.text-template"},
        {"ods", "archive.container-type.ods", OpenDocument, Zip, "application/vnd.oasis.opendocument.spreadsheet"},
        {"ots", "archive.container-type.ots", OpenDocument, Zip,
         "application/vnd.oasis.opendocument.spreadsheet-template"},
        {"odp", "archive.container-type.odp", OpenDocument, Zip, "application/vnd.oasis.opendocument.presentation"},
        {"otp", "archive.container-type.otp", OpenDocument, Zip,
         "application/vnd.oasis.opendocument.presentation-template"},
        {"odg", "archive.container-type.odg", OpenDocument, Zip, "application/vnd.oasis.opendocument.graphics"},
        {"otg", "archive.container-type.otg", OpenDocument, Zip,
         "application/vnd.oasis.opendocument.graphics-template"},
        {"odf", "archive.container-type.odf", OpenDocument, Zip, "application/vnd.oasis.opendocument.formula"},
        {"odb", "archive.container-type.odb", OpenDocument, Zip, "application/vnd.oasis.opendocument.base"},
        {"epub", "archive.container-type.epub", Books, Zip, "application/epub+zip"},
        {"cbz", "archive.container-type.cbz", Books, Zip, "application/vnd.comicbook+zip"},
        {"cbr", "archive.container-type.cbr", Books, Rar, "application/vnd.comicbook-rar"},
        {"cb7", "archive.container-type.cb7", Books, SevenZip, "application/x-cb7"},
        {"cbt", "archive.container-type.cbt", Books, Tar, "application/x-cbt"},
        {"xpi", "archive.container-type.xpi", Packages, Zip, "application/x-xpinstall"},
        {"vsix", "archive.container-type.vsix", Packages, Zip, "", true},
        {"nupkg", "archive.container-type.nupkg", Packages, Zip, "", true},
        {"whl", "archive.container-type.whl", Packages, Zip, "", true},
        {"egg", "archive.container-type.egg", Packages, Zip, "", true},
        {"oxt", "archive.container-type.oxt", Packages, Zip, "application/vnd.openofficeorg.extension"},
        {"ipa", "archive.container-type.ipa", Packages, Zip, "", true},
        {"appx", "archive.container-type.appx", Packages, Zip, "application/appx"},
        {"msix", "archive.container-type.msix", Packages, Zip, "application/msix"},
        {"crate", "archive.container-type.crate", Packages, TarGzip, "", true},
        {"gem", "archive.container-type.gem", Packages, Tar, "", true},
        {"kmz", "archive.container-type.kmz", Graphics, Zip, "application/vnd.google-earth.kmz"},
        {"3mf", "archive.container-type.3mf", Graphics, Zip, "model/3mf"},
        {"usdz", "archive.container-type.usdz", Graphics, Zip, "", true},
        {"ora", "archive.container-type.ora", Graphics, Zip, "image/openraster"},
        {"kra", "archive.container-type.kra", Graphics, Zip, "application/x-krita"},
        {"mcpack", "archive.container-type.mcpack", Games, Zip, "", true},
        {"mcworld", "archive.container-type.mcworld", Games, Zip, "", true},
        {"mcaddon", "archive.container-type.mcaddon", Games, Zip, "", true},
        {"mctemplate", "archive.container-type.mctemplate", Games, Zip, "", true},
        {"mrpack", "archive.container-type.mrpack", Games, Zip, "application/x-modrinth-modpack+zip"},
        {"pk3", "archive.container-type.pk3", Games, Zip, "", true},
        {"pk4", "archive.container-type.pk4", Games, Zip, "", true},
        {"love", "archive.container-type.love", Games, Zip, "", true},
        {"sb3", "archive.container-type.sb3", Games, Zip, "", true},
    });
  } // namespace archive_container_table
  // The one list of archive containers: recognition, the setting, the Settings page and the tests read it.
  using archive_container_table::kArchiveContainerTypes;
  inline constexpr std::size_t kArchiveContainerCount = kArchiveContainerTypes.size();
  static_assert(
      std::ranges::none_of(
          kArchiveContainerTypes,
          [](const ArchiveContainerType& type) { return type.browsesByDefault && !type.mime.empty(); }
      ),
      "a type that browses by default has no content type of its own"
  );

  // Which types open in the archive browser: bit i is kArchiveContainerTypes[i].
  using ArchiveContainerSet = std::bitset<kArchiveContainerCount>;

  // The types marked browsesByDefault: the default of the open_as_archive setting.
  constexpr ArchiveContainerSet archiveContainersBrowsingByDefault() {
    ArchiveContainerSet set;
    for (std::size_t index = 0; index < kArchiveContainerCount; ++index) {
      set.set(index, kArchiveContainerTypes[index].browsesByDefault);
    }
    return set;
  }

  constexpr std::string_view archiveFamilyLabelKey(ArchiveFamily family) {
    switch (family) {
    case ArchiveFamily::Java:
      return "archive.container-family.java";
    case ArchiveFamily::Android:
      return "archive.container-family.android";
    case ArchiveFamily::OfficeOpenXml:
      return "archive.container-family.office-open-xml";
    case ArchiveFamily::OpenDocument:
      return "archive.container-family.opendocument";
    case ArchiveFamily::Books:
      return "archive.container-family.books";
    case ArchiveFamily::Packages:
      return "archive.container-family.packages";
    case ArchiveFamily::Graphics:
      return "archive.container-family.graphics";
    case ArchiveFamily::Games:
      return "archive.container-family.games";
    }
    return {};
  }

  // The index of the type spelled `name` in settings.toml, exactly as the table spells it.
  constexpr std::optional<std::size_t> archiveContainerByName(std::string_view name) {
    for (std::size_t index = 0; index < kArchiveContainerCount; ++index) {
      if (kArchiveContainerTypes[index].name == name) {
        return index;
      }
    }
    return std::nullopt;
  }
} // namespace luciole
