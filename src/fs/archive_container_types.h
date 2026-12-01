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
        {"jar", "fs.archive-container-types.jar", Java, Zip, "application/java-archive"},
        {"war", "fs.archive-container-types.war", Java, Zip, ""},
        {"ear", "fs.archive-container-types.ear", Java, Zip, "", true},
        {"aar", "fs.archive-container-types.aar", Java, Zip, "", true},
        {"apk", "fs.archive-container-types.apk", Android, Zip, "application/vnd.android.package-archive"},
        {"aab", "fs.archive-container-types.aab", Android, Zip, "application/vnd.android.app-bundle"},
        {"apks", "fs.archive-container-types.apks", Android, Zip, "", true},
        {"xapk", "fs.archive-container-types.xapk", Android, Zip, "", true},
        {"docx", "fs.archive-container-types.docx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.wordprocessingml.document"},
        {"docm", "fs.archive-container-types.docm", OfficeOpenXml, Zip,
         "application/vnd.ms-word.document.macroEnabled.12"},
        {"dotx", "fs.archive-container-types.dotx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.wordprocessingml.template"},
        {"dotm", "fs.archive-container-types.dotm", OfficeOpenXml, Zip,
         "application/vnd.ms-word.template.macroEnabled.12"},
        {"xlsx", "fs.archive-container-types.xlsx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"},
        {"xlsm", "fs.archive-container-types.xlsm", OfficeOpenXml, Zip,
         "application/vnd.ms-excel.sheet.macroEnabled.12"},
        {"xltx", "fs.archive-container-types.xltx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.spreadsheetml.template"},
        {"xltm", "fs.archive-container-types.xltm", OfficeOpenXml, Zip,
         "application/vnd.ms-excel.template.macroEnabled.12"},
        {"pptx", "fs.archive-container-types.pptx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.presentationml.presentation"},
        {"pptm", "fs.archive-container-types.pptm", OfficeOpenXml, Zip,
         "application/vnd.ms-powerpoint.presentation.macroEnabled.12"},
        {"potx", "fs.archive-container-types.potx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.presentationml.template"},
        {"potm", "fs.archive-container-types.potm", OfficeOpenXml, Zip,
         "application/vnd.ms-powerpoint.template.macroEnabled.12"},
        {"ppsx", "fs.archive-container-types.ppsx", OfficeOpenXml, Zip,
         "application/vnd.openxmlformats-officedocument.presentationml.slideshow"},
        {"odt", "fs.archive-container-types.odt", OpenDocument, Zip, "application/vnd.oasis.opendocument.text"},
        {"ott", "fs.archive-container-types.ott", OpenDocument, Zip,
         "application/vnd.oasis.opendocument.text-template"},
        {"ods", "fs.archive-container-types.ods", OpenDocument, Zip, "application/vnd.oasis.opendocument.spreadsheet"},
        {"ots", "fs.archive-container-types.ots", OpenDocument, Zip,
         "application/vnd.oasis.opendocument.spreadsheet-template"},
        {"odp", "fs.archive-container-types.odp", OpenDocument, Zip, "application/vnd.oasis.opendocument.presentation"},
        {"otp", "fs.archive-container-types.otp", OpenDocument, Zip,
         "application/vnd.oasis.opendocument.presentation-template"},
        {"odg", "fs.archive-container-types.odg", OpenDocument, Zip, "application/vnd.oasis.opendocument.graphics"},
        {"otg", "fs.archive-container-types.otg", OpenDocument, Zip,
         "application/vnd.oasis.opendocument.graphics-template"},
        {"odf", "fs.archive-container-types.odf", OpenDocument, Zip, "application/vnd.oasis.opendocument.formula"},
        {"odb", "fs.archive-container-types.odb", OpenDocument, Zip, "application/vnd.oasis.opendocument.base"},
        {"epub", "fs.archive-container-types.epub", Books, Zip, "application/epub+zip"},
        {"cbz", "fs.archive-container-types.cbz", Books, Zip, "application/vnd.comicbook+zip"},
        {"cbr", "fs.archive-container-types.cbr", Books, Rar, "application/vnd.comicbook-rar"},
        {"cb7", "fs.archive-container-types.cb7", Books, SevenZip, "application/x-cb7"},
        {"cbt", "fs.archive-container-types.cbt", Books, Tar, "application/x-cbt"},
        {"xpi", "fs.archive-container-types.xpi", Packages, Zip, "application/x-xpinstall"},
        {"vsix", "fs.archive-container-types.vsix", Packages, Zip, "", true},
        {"nupkg", "fs.archive-container-types.nupkg", Packages, Zip, "", true},
        {"whl", "fs.archive-container-types.whl", Packages, Zip, "", true},
        {"egg", "fs.archive-container-types.egg", Packages, Zip, "", true},
        {"oxt", "fs.archive-container-types.oxt", Packages, Zip, "application/vnd.openofficeorg.extension"},
        {"ipa", "fs.archive-container-types.ipa", Packages, Zip, "", true},
        {"appx", "fs.archive-container-types.appx", Packages, Zip, "application/appx"},
        {"msix", "fs.archive-container-types.msix", Packages, Zip, "application/msix"},
        {"crate", "fs.archive-container-types.crate", Packages, TarGzip, "", true},
        {"gem", "fs.archive-container-types.gem", Packages, Tar, "", true},
        {"kmz", "fs.archive-container-types.kmz", Graphics, Zip, "application/vnd.google-earth.kmz"},
        {"3mf", "fs.archive-container-types.3mf", Graphics, Zip, "model/3mf"},
        {"usdz", "fs.archive-container-types.usdz", Graphics, Zip, "", true},
        {"ora", "fs.archive-container-types.ora", Graphics, Zip, "image/openraster"},
        {"kra", "fs.archive-container-types.kra", Graphics, Zip, "application/x-krita"},
        {"mcpack", "fs.archive-container-types.mcpack", Games, Zip, "", true},
        {"mcworld", "fs.archive-container-types.mcworld", Games, Zip, "", true},
        {"mcaddon", "fs.archive-container-types.mcaddon", Games, Zip, "", true},
        {"mctemplate", "fs.archive-container-types.mctemplate", Games, Zip, "", true},
        {"mrpack", "fs.archive-container-types.mrpack", Games, Zip, "application/x-modrinth-modpack+zip"},
        {"pk3", "fs.archive-container-types.pk3", Games, Zip, "", true},
        {"pk4", "fs.archive-container-types.pk4", Games, Zip, "", true},
        {"love", "fs.archive-container-types.love", Games, Zip, "", true},
        {"sb3", "fs.archive-container-types.sb3", Games, Zip, "", true},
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
      return "fs.archive-container-types.family-java";
    case ArchiveFamily::Android:
      return "fs.archive-container-types.family-android";
    case ArchiveFamily::OfficeOpenXml:
      return "fs.archive-container-types.family-office-open-xml";
    case ArchiveFamily::OpenDocument:
      return "fs.archive-container-types.family-opendocument";
    case ArchiveFamily::Books:
      return "fs.archive-container-types.family-books-and-comics";
    case ArchiveFamily::Packages:
      return "fs.archive-container-types.family-extensions-and-packages";
    case ArchiveFamily::Graphics:
      return "fs.archive-container-types.family-graphics-maps-and-3d";
    case ArchiveFamily::Games:
      return "fs.archive-container-types.family-games-and-projects";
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
