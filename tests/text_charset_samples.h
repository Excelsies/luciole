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
    // The right reading's place at the latest in the list of a build with the detector and in that of a build without,
    // which has only the plausibility order. The places past the first two are texts that the character tables cannot
    // tell from another encoding's reading: Hangul read as Japanese or Chinese, Hebrew as Cyrillic or Greek, Turkish
    // as Western, Czech in ISO-8859-2 as Latin-1, and a word or two with the detector guessing another encoding.
    std::size_t maxRankWithDetector;
    std::size_t maxRankWithoutDetector;
    // A few bytes that read as sensible text in other encodings too, so the list may hold DOS and Mac readings; only
    // the right reading's place is held.
    bool ambiguous = false;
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
         0, 0},
        {"ISO-8859-1", "ISO-8859-1",
         "4469652053747261df652066fc68727420fc62657220646965204272fc63"
         "6b65207a756d2047e4737465686175732e0a4be4736520756e64204272f6"
         "746368656e20676962742065732066fc72207a776569204575726f2c2075"
         "6e6420646572204b616666656520697374206772617469732e0a",
         "Die Straße führt über die Brücke zum Gästehaus.\nKäse und Brötchen gibt es für zwei Euro, und der Kaffee ist "
         "gratis.\n",
         0, 0},
        {"ISO-8859-15", "ISO-8859-15",
         "4c652063bd7572206465206c27bd7576726520636ffb746520313520a420"
         "3a20756e2070726978207472e87320e96c6576e92e0a4d616973206c27e9"
         "74e9206172726976652c206574206c652073bd7572206465205a6fe92061"
         "2064e96ae02072e973657276e92e0a",
         "Le cœur de l'œuvre coûte 15 € : un prix très élevé.\nMais l'été arrive, et le sœur de Zoé a déjà réservé.\n",
         1, 0},
        {"Windows-1251", "WINDOWS-1251",
         "cff0e8e2e5f22c20ece8f02120ddf2ee20ede5e1eeebfcf8eee920f2e5ea"
         "f1f220ede020f0f3f1f1eaeeec20ffe7fbeae52e0ad1e5e3eee4edff20f5"
         "eef0eef8e0ff20efeee3eee4e02c20e820ecfb20e8e4b8ec20e3f3ebfff2"
         "fc20e220efe0f0ea2e0a",
         "Привет, мир! Это небольшой текст на русском языке.\nСегодня хорошая погода, и мы идём гулять в парк.\n", 0,
         0},
        {"KOI8-R", "KOI8-R",
         "f0d2c9d7c5d42c20cdc9d22120fcd4cf20cec5c2cfccd8dbcfca20d4c5cb"
         "d3d420cec120d2d5d3d3cbcfcd20d1dad9cbc52e0af3c5c7cfc4ced120c8"
         "cfd2cfdbc1d120d0cfc7cfc4c12c20c920cdd920c9c4a3cd20c7d5ccd1d4"
         "d820d720d0c1d2cb2e0a",
         "Привет, мир! Это небольшой текст на русском языке.\nСегодня хорошая погода, и мы идём гулять в парк.\n", 0,
         0},
        {"Shift_JIS", "SHIFT_JIS",
         "82b182ea82cd93fa967b8cea82cc8365834c8358836782c582b781420a8d"
         "a193fa82cd93568b4382aa82a282a282cc82c581418cf6898082d68e5595"
         "e082c98d7382ab82dc82b781420a",
         "これは日本語のテキストです。\n今日は天気がいいので、公園へ散歩に行きます。\n", 0, 0},
        {"EUC-JP", "EUC-JP",
         "a4b3a4eca4cfc6fccbdcb8eca4cea5c6a5ada5b9a5c8a4c7a4b9a1a30aba"
         "a3c6fca4cfc5b7b5a4a4aca4a4a4a4a4cea4c7a1a2b8f8b1e0a4d8bbb6ca"
         "e2a4cbb9d4a4ada4dea4b9a1a30a",
         "これは日本語のテキストです。\n今日は天気がいいので、公園へ散歩に行きます。\n", 0, 0},
        {"GBK", "GBK",
         "d5e2cac7d2bbb6ced6d0cec4cec4b1bea1a30abdf1ccecccecc6f8badcba"
         "c3a3acced2c3c7c8a5b9abd4b0c9a2b2bda3acc8bbbaf3bbd8bcd2b3d4b7"
         "b9a1a30a",
         "这是一段中文文本。\n今天天气很好，我们去公园散步，然后回家吃饭。\n", 0, 0},
        {"GB18030", "GB18030",
         "d5e2cac7d2bbb6ced6d0cec4cec4b1bea3acb0fcbaacc9fac6a7d7d69532"
         "8236a1a30abdf1ccecccecc6f8badcbac3a3acced2c3c7c8a5b9abd4b0c9"
         "a2b2bda3acc8bbbaf3bbd8bcd2b3d4b7b9a1a30a",
         "这是一段中文文本，包含生僻字𠀀。\n今天天气很好，我们去公园散步，然后回家吃饭。\n", 0, 0},
        {"Big5", "BIG5",
         "b36fac4fa440ac71a4a4a4e5a4e5a672a1430aa4b5a4d1a4d1aef0abdca6"
         "6ea141a7daadcca568a4bdb6e9b4b2a842a141b54dabe1a65eae61a659b6"
         "baa1430a",
         "這是一段中文文字。\n今天天氣很好，我們去公園散步，然後回家吃飯。\n", 0, 0},
        {"EUC-KR", "EUC-KR",
         "c0ccb0cdc0ba20c7d1b1b9beee20c5d8bdbac6aec0d4b4cfb4d92e0abfc0"
         "b4c3c0ba20b3afbebeb0a120c1c1bec6bcad20b0f8bff8bfa120bbeac3a5"
         "c7cfb7af20b0a9b4cfb4d92e0a",
         "이것은 한국어 텍스트입니다.\n오늘은 날씨가 좋아서 공원에 산책하러 갑니다.\n", 0, 2},
        {"EUC-KR Latin", "EUC-KR",
         "415049b8a620bbe7bfebc7d8bcad2057696e646f7773bfa1bcad20bdc7c7"
         "e0c7d5b4cfb4d92e0a476974487562bfa12070757368c7d120b5da204349"
         "b0a120b3a1b3aab1e2b8a620b1e2b4d9b8b3b4cfb4d92e0a",
         "API를 사용해서 Windows에서 실행합니다.\nGitHub에 push한 뒤 CI가 끝나기를 기다립니다.\n", 0, 2},
        {"Czech 1250", "WINDOWS-1250",
         "50f8ed6c699a209e6c759d6f75e86bfd206bf9f220fa70ec6c20efe16265"
         "6c736be920f364792e0a446e6573206a65206b72e1736ee920706fe86173"
         "ed2c20612070726f746f2070f96a64656d65206e612070726f6368e17a6b"
         "7520646f207061726b752e0a",
         "Příliš žluťoučký kůň úpěl ďábelské ódy.\nDnes je krásné počasí, a proto půjdeme na procházku do parku.\n", 0,
         0},
        {"Czech 8859-2", "ISO-8859-2",
         "50f8ed6c69b920be6c75bb6f75e86bfd206bf9f220fa70ec6c20efe16265"
         "6c736be920f364792e0a446e6573206a65206b72e1736ee920706fe86173"
         "ed2c20612070726f746f2070f96a64656d65206e612070726f6368e17a6b"
         "7520646f207061726b752e0a",
         "Příliš žluťoučký kůň úpěl ďábelské ódy.\nDnes je krásné počasí, a proto půjdeme na procházku do parku.\n", 0,
         4},
        {"Polish 1250", "WINDOWS-1250",
         "5a61bff3b3e62067ea9c6cb9206a619ff12c20706f776965647a6961b320"
         "737461727920637ab36f7769656b2e0a447a697369616a206a65737420b3"
         "61646e6120706f676f64612c207769ea632070f36a647a69656d79206e61"
         "2073706163657220646f207061726b752e0a",
         "Zażółć gęślą jaźń, powiedział stary człowiek.\nDzisiaj jest ładna pogoda, więc pójdziemy na spacer do "
         "parku.\n",
         0, 0},
        {"Polish 8859-2", "ISO-8859-2",
         "5a61bff3b3e62067eab66cb1206a61bcf12c20706f776965647a6961b320"
         "737461727920637ab36f7769656b2e0a447a697369616a206a65737420b3"
         "61646e6120706f676f64612c207769ea632070f36a647a69656d79206e61"
         "2073706163657220646f207061726b752e0a",
         "Zażółć gęślą jaźń, powiedział stary człowiek.\nDzisiaj jest ładna pogoda, więc pójdziemy na spacer do "
         "parku.\n",
         0, 2},
        {"Turkish 1254", "WINDOWS-1254",
         "427567fc6e206861766120e76f6b2067fc7a656c2c2062752079fc7a6465"
         "6e207061726b612079fc72fc79fcfe652067696469796f72757a2e0ade69"
         "fe6c6927646520f6f06c652079656d65f06920796564696b2c2061f061e7"
         "6c6172fd6e2067f66c676573696e64652064696e6c656e64696b2e0a",
         "Bugün hava çok güzel, bu yüzden parka yürüyüşe gidiyoruz.\nŞişli'de öğle yemeği yedik, ağaçların gölgesinde "
         "dinlendik.\n",
         0, 4},
        {"Vietnamese 1258", "WINDOWS-1258",
         "48f46d206e6179207472f5cc6920f065f2702c206368fa6e6720746120f0"
         "69206461f26f2074726f6e672063f46e67207669ea6e2e0a58696e206368"
         "e06f207468eaec206769f5ec692c20f0e279206ce020f06f61f26e2076e3"
         "6e2062e3cc6e67207469eaec6e67205669eaf2742e0a",
         "Hôm nay trời đẹp, chúng ta đi dạo trong công viên.\nXin chào thế giới, đây là đoạn văn bằng tiếng Việt.\n", 0,
         2},
        {"Greek 1253", "WINDOWS-1253",
         "d3deece5f1e120ef20eae1e9f1fcf220e5dfede1e920f9f1e1dfeff22c20"
         "e3e92720e1f5f4fc20e8e120f0dcece520ece9e120e2fcebf4e120f3f4ef"
         "20f0dcf1eaef2e0acae1ebe7ecddf1e120eafcf3ece52c20e1f5f4fc20e5"
         "dfede1e920ddede120eae5dfece5edef20f3f4e120e5ebebe7ede9eadc2e"
         "0a",
         "Σήμερα ο καιρός είναι ωραίος, γι' αυτό θα πάμε μια βόλτα στο πάρκο.\nΚαλημέρα κόσμε, αυτό είναι ένα κείμενο "
         "στα ελληνικά.\n",
         0, 0},
        {"Hebrew 1255", "WINDOWS-1255",
         "e4e9e5ed20eee6e220e4e0e5e5e9f820e9f4e420e5ecebef20f0ecea20ec"
         "e8e9e9ec20e1f4e0f8f72e0af9ece5ed20f2e5eced2c20e6e4e520e8f7f1"
         "e820f7f6f820e1f2e1f8e9fa2e0a",
         "היום מזג האוויר יפה ולכן נלך לטייל בפארק.\nשלום עולם, זהו טקסט קצר בעברית.\n", 0, 3},
        {"Arabic 1256", "WINDOWS-1256",
         "c7e1d8ded320cce3ede120c7e1ede6e3a120e1d0e1df20d3e4d0e5c820c5"
         "e1ec20c7e1e3cae4d2e52e0ae3d1cdc8c720c8c7e1dac7e1e3a120e5d0c7"
         "20e4d520ded5edd120c8c7e1e1dbc920c7e1dad1c8edc92e0a",
         "الطقس جميل اليوم، لذلك سنذهب إلى المتنزه.\nمرحبا بالعالم، هذا نص قصير باللغة العربية.\n", 0, 0},
        {"Thai TIS-620", "TIS-620",
         "c7d1b9b9d5e9cdd2a1d2c8b4d5c1d2a120e0c3d2a8d6a7e4bbe0b4d4b9e0"
         "c5e8b9b7d5e8cac7b9cad2b8d2c3b3d00acac7d1cab4d5aad2c7e2c5a120"
         "b9d5e8a4d7cda2e9cda4c7d2c1cad1e9b920e620c0d2c9d2e4b7c20a",
         "วันนี้อากาศดีมาก เราจึงไปเดินเล่นที่สวนสาธารณะ\nสวัสดีชาวโลก นี่คือข้อความสั้น ๆ ภาษาไทย\n", 0, 0},
        {"Shift_JIS Latin", "SHIFT_JIS",
         "507974686f6e82c58f9182a282bd8376838d834f8389838082f04c696e75"
         "788fe382c593ae82a982b781420a47697448756282c97075736882b582c4"
         "434982aa919682e982cc82f091d282c281420a",
         "Pythonで書いたプログラムをLinux上で動かす。\nGitHubにpushしてCIが走るのを待つ。\n", 0, 0},
        {"Shift_JIS half-width", "SHIFT_JIS",
         "c3deb0c093fc97cdccabb0d182cc8a6d94460abaddcbdfadb0c082f08dc4"
         "8b4e93ae82b582c482ad82be82b382a281420a",
         "ﾃﾞｰﾀ入力ﾌｫｰﾑの確認\nｺﾝﾋﾟｭｰﾀを再起動してください。\n", 0, 0},
        {"Russian caps", "WINDOWS-1251",
         "c3cbc0c2c020cfc5d0c2c0df0ac220ede0f7e0ebe520e1fbebee20f1ebee"
         "e2ee2c20e820f1ebeee2ee20e1fbebee20f320ebfee4e5e92e0a",
         "ГЛАВА ПЕРВАЯ\nВ начале было слово, и слово было у людей.\n", 0, 0},
        {"Russian all caps", "WINDOWS-1251",
         "c2cdc8ccc0cdc8c52120cecfc0d1cdc0df20c7cecdc02e20cdc520c2d5ce"
         "c4c8d2dc20c1c5c720d0c0c7d0c5d8c5cdc8df2e0ad1cfc0d1c8c1ce20c7"
         "c020cfcecdc8ccc0cdc8c52e0a",
         "ВНИМАНИЕ! ОПАСНАЯ ЗОНА. НЕ ВХОДИТЬ БЕЗ РАЗРЕШЕНИЯ.\nСПАСИБО ЗА ПОНИМАНИЕ.\n", 0, 0},
        {"Symbols 1252", "WINDOWS-1252",
         "496c2066616974203230b043206465686f72733b206c6120737572666163"
         "65206573742064652078b2206de8747265732e0a4e616d65ae2065742057"
         "696e646f77739920736f6e7420646573206d6172717565733b2061d76220"
         "3d2031322e20436166e9206372e86d652e0a",
         "Il fait 20°C dehors; la surface est de x² mètres.\nName® et Windows™ sont des marques; a×b = 12. Café "
         "crème.\n",
         0, 0},
        {"Czech short", "WINDOWS-1250", "8e6c759d6f75e86bfd206bf9f20a", "Žluťoučký kůň\n", 1, 1},
        {"Czech short 8859-2", "ISO-8859-2", "ae6c75bb6f75e86bfd206bf9f20a", "Žluťoučký kůň\n", 4, 3},
        {"Polish short", "WINDOWS-1250", "5a61bff3b3e62067ea9c6cb90a", "Zażółć gęślą\n", 1, 0},
        {"Turkish short", "WINDOWS-1254", "de69fe6c6920e761f06c6179616e0a", "Şişli çağlayan\n", 0, 4},
        // Short inputs.
        {"Naive euro lines", "WINDOWS-1252", "6e61ef766520800d0a626574610d0a776569df0d0a",
         "na\u00efve \u20ac\r\nbeta\r\nwei\u00df\r\n", 0, 0},
        {"Shift_JIS two kana", "SHIFT_JIS", "82b182f10a", "こん\n", 0, 0, true},
        {"Shift_JIS two kana 2", "SHIFT_JIS", "82a982c80a", "かな\n", 0, 0, true},
        {"EUC-JP two kana", "EUC-JP", "a4aba4ca0a", "かな\n", 0, 0, true},
        {"One accented word", "WINDOWS-1252", "636166e90a", "café\n", 0, 0},
        {"Russian two words KOI8-R", "KOI8-R", "f0d2c9d7c5d420cdc9d20a", "Привет мир\n", 0, 0, true},
        {"Russian two words 1251", "WINDOWS-1251", "cff0e8e2e5f220ece8f00a", "Привет мир\n", 0, 0, true},
        {"Greek words 1253", "WINDOWS-1253", "a2edede120eae1e920b8ebebe70a", "Άννα και Έλλη\n", 0, 2, true},
        {"Greek words 8859-7", "ISO-8859-7", "b6edede120eae1e920b8ebebe70a", "Άννα και Έλλη\n", 0, 3, true},
        // A Shift_JIS text with a single-byte backslash or tilde reads as CP932, which writes them as such; one with
        // only the byte 5C as the second byte of a two-byte character stays Shift_JIS.
        {"CP932 path", "CP932", "433a5c6469725c82b182f10a", "C:\\dir\\こん\n", 0, 0, true},
        {"CP932 tilde", "CP932", "7e82b182f10a", "~こん\n", 0, 0, true},
        {"Shift_JIS marks えっ", "SHIFT_JIS", "82a682a681638163814981480a", "ええ……！？\n", 0, 0, true},
        {"EUC-JP marks えっ", "EUC-JP", "a4a8a4a8a1c4a1c4a1aaa1a90a", "ええ……！？\n", 0, 0, true},
        {"Shift_JIS marks えっ2", "SHIFT_JIS", "82a682c181498148816381630a", "えっ！？……\n", 0, 0, true},
        {"EUC-JP marks えっ2", "EUC-JP", "a4a8a4c3a1aaa1a9a1c4a1c40a", "えっ！？……\n", 0, 0, true},
        {"Shift_JIS marks かぎ", "SHIFT_JIS", "8177817582a0817681780a", "『「あ」』\n", 0, 0, true},
        {"EUC-JP marks かぎ", "EUC-JP", "a1d8a1d6a4a2a1d7a1d90a", "『「あ」』\n", 0, 0, true},
        {"Shift_JIS trail 5C", "SHIFT_JIS", "955c82b182f10a", "表こん\n", 0, 0, true},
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
