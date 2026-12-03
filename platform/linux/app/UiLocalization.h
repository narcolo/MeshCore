#pragma once

#include <initializer_list>
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace meshcore_linux {

using UiLanguage = std::string_view;
inline constexpr UiLanguage kEnglishLanguage = "en";
inline constexpr UiLanguage kPolishLanguage = "pl";
using UiTextDictionary = std::unordered_map<std::string_view, std::string_view>;
using UiTextArguments = std::initializer_list<std::pair<std::string_view, std::string_view>>;

struct UiLanguageEntry {
  UiLanguage id;
  std::string_view label_key;
  const UiTextDictionary& (*dictionary)();
};

const UiTextDictionary& englishUiDictionary();
const UiTextDictionary& polishUiDictionary();
const std::vector<UiLanguageEntry>& uiLanguages();
size_t uiLanguageIndex(UiLanguage language);
UiLanguage uiLanguageAt(size_t index);
std::vector<std::string_view> uiTranslationKeys();
std::string uiLookupWithFallback(const UiTextDictionary& selected,
                                 const UiTextDictionary& english, std::string_view key);
std::string uiText(UiLanguage language, std::string_view key);
std::string uiFormat(UiLanguage language, std::string_view key, UiTextArguments arguments = {});
std::string uiTranslateKnownEnglish(UiLanguage language, std::string_view english_text);
std::string uiDisplaySender(UiLanguage language, std::string_view sender,
                            bool outgoing, bool direct_message);
bool uiDictionariesHaveSameKeys();

}  // namespace meshcore_linux
