#pragma once

#include "test_check.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Text in each legacy encoding the charset tests use: a few realistic sentences, the bytes of the real encoding written
// as hex, and what they say in UTF-8. The bytes come from the encodings' own converters, not from the code under test.
namespace luciole::test {
  struct CharsetSample {
    std::string_view label;
    std::string_view charset;
    std::string_view hex;
    std::string_view text;
    // The right reading's place in the list of a build with no detector, which has only the plausibility order. EUC-KR
    // is the one sample the order does not settle: Hangul read as Japanese or Chinese text is just as plausible.
    std::size_t maxRankWithoutDetector;
  };

  inline std::string fromHex(std::string_view hex) {
    TEST_CHECK(hex.size() % 2 == 0);
    std::string bytes;
    bytes.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
      bytes.push_back(static_cast<char>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
    }
    return bytes;
  }

  inline const std::vector<CharsetSample>& charsetSamples() {
    static const std::vector<CharsetSample> list{
        {"Windows-1252", "WINDOWS-1252",
         "4ff920657374206c9268f474656c203f20496c2073652074726f75766520"
         "7072e873206465206c6120676172652c20e02063f474e920647520636166"
         "e920ab204c6520536f6c65696c20bb2e0a4c657320656e66616e7473206f"
         "6e74206d616e67e920646573206372ea7065732065742062752064752074"
         "68e920e0206c92e9636f6c652e0a",
         "Où est l’hôtel ? Il se trouve près de la gare, à côté du café « Le Soleil ».\nLes enfants ont mangé des "
         "crêpes et bu du thé à l’école.\n",
         0},
        {"ISO-8859-1", "ISO-8859-1",
         "4469652053747261df652066fc68727420fc62657220646965204272fc63"
         "6b65207a756d2047e4737465686175732e0a4be4736520756e64204272f6"
         "746368656e20676962742065732066fc72207a776569204575726f2c2075"
         "6e6420646572204b616666656520697374206772617469732e0a",
         "Die Straße führt über die Brücke zum Gästehaus.\nKäse und Brötchen gibt es für zwei Euro, und der Kaffee ist "
         "gratis.\n",
         0},
        {"ISO-8859-15", "ISO-8859-15",
         "4c652063bd7572206465206c27bd7576726520636ffb746520313520a420"
         "3a20756e2070726978207472e87320e96c6576e92e0a4d616973206c27e9"
         "74e9206172726976652c206574206c652073bd7572206465205a6fe92061"
         "2064e96ae02072e973657276e92e0a",
         "Le cœur de l'œuvre coûte 15 € : un prix très élevé.\nMais l'été arrive, et le sœur de Zoé a déjà réservé.\n",
         0},
        {"Windows-1251", "WINDOWS-1251",
         "cff0e8e2e5f22c20ece8f02120ddf2ee20ede5e1eeebfcf8eee920f2e5ea"
         "f1f220ede020f0f3f1f1eaeeec20ffe7fbeae52e0ad1e5e3eee4edff20f5"
         "eef0eef8e0ff20efeee3eee4e02c20e820ecfb20e8e4b8ec20e3f3ebfff2"
         "fc20e220efe0f0ea2e0a",
         "Привет, мир! Это небольшой текст на русском языке.\nСегодня хорошая погода, и мы идём гулять в парк.\n", 0},
        {"KOI8-R", "KOI8-R",
         "f0d2c9d7c5d42c20cdc9d22120fcd4cf20cec5c2cfccd8dbcfca20d4c5cb"
         "d3d420cec120d2d5d3d3cbcfcd20d1dad9cbc52e0af3c5c7cfc4ced120c8"
         "cfd2cfdbc1d120d0cfc7cfc4c12c20c920cdd920c9c4a3cd20c7d5ccd1d4"
         "d820d720d0c1d2cb2e0a",
         "Привет, мир! Это небольшой текст на русском языке.\nСегодня хорошая погода, и мы идём гулять в парк.\n", 0},
        {"Shift_JIS", "SHIFT_JIS",
         "82b182ea82cd93fa967b8cea82cc8365834c8358836782c582b781420a8d"
         "a193fa82cd93568b4382aa82a282a282cc82c581418cf6898082d68e5595"
         "e082c98d7382ab82dc82b781420a",
         "これは日本語のテキストです。\n今日は天気がいいので、公園へ散歩に行きます。\n", 0},
        {"EUC-JP", "EUC-JP",
         "a4b3a4eca4cfc6fccbdcb8eca4cea5c6a5ada5b9a5c8a4c7a4b9a1a30aba"
         "a3c6fca4cfc5b7b5a4a4aca4a4a4a4a4cea4c7a1a2b8f8b1e0a4d8bbb6ca"
         "e2a4cbb9d4a4ada4dea4b9a1a30a",
         "これは日本語のテキストです。\n今日は天気がいいので、公園へ散歩に行きます。\n", 0},
        {"GBK", "GBK",
         "d5e2cac7d2bbb6ced6d0cec4cec4b1bea1a30abdf1ccecccecc6f8badcba"
         "c3a3acced2c3c7c8a5b9abd4b0c9a2b2bda3acc8bbbaf3bbd8bcd2b3d4b7"
         "b9a1a30a",
         "这是一段中文文本。\n今天天气很好，我们去公园散步，然后回家吃饭。\n", 0},
        {"GB18030", "GB18030",
         "d5e2cac7d2bbb6ced6d0cec4cec4b1bea3acb0fcbaacc9fac6a7d7d69532"
         "8236a1a30abdf1ccecccecc6f8badcbac3a3acced2c3c7c8a5b9abd4b0c9"
         "a2b2bda3acc8bbbaf3bbd8bcd2b3d4b7b9a1a30a",
         "这是一段中文文本，包含生僻字𠀀。\n今天天气很好，我们去公园散步，然后回家吃饭。\n", 0},
        {"Big5", "BIG5",
         "b36fac4fa440ac71a4a4a4e5a4e5a672a1430aa4b5a4d1a4d1aef0abdca6"
         "6ea141a7daadcca568a4bdb6e9b4b2a842a141b54dabe1a65eae61a659b6"
         "baa1430a",
         "這是一段中文文字。\n今天天氣很好，我們去公園散步，然後回家吃飯。\n", 0},
        {"EUC-KR", "EUC-KR",
         "c0ccb0cdc0ba20c7d1b1b9beee20c5d8bdbac6aec0d4b4cfb4d92e0abfc0"
         "b4c3c0ba20b3afbebeb0a120c1c1bec6bcad20b0f8bff8bfa120bbeac3a5"
         "c7cfb7af20b0a9b4cfb4d92e0a",
         "이것은 한국어 텍스트입니다.\n오늘은 날씨가 좋아서 공원에 산책하러 갑니다.\n", 2},
    };
    return list;
  }

  // The sample named `label`.
  inline const CharsetSample& charsetSample(std::string_view label) {
    for (const auto& sample : charsetSamples()) {
      if (sample.label == label) {
        return sample;
      }
    }
    failCheck("charsetSample: no sample has this label");
  }
} // namespace luciole::test
