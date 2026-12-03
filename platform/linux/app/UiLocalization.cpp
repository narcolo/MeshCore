#include "UiLocalization.h"

#include <algorithm>

namespace meshcore_linux {
namespace {
std::string substitute(std::string text, UiTextArguments arguments)
{
  for (const auto& [name, value] : arguments) {
    const std::string token = "{" + std::string(name) + "}";
    size_t position = 0;
    while ((position = text.find(token, position)) != std::string::npos) {
      text.replace(position, token.size(), value);
      position += value.size();
    }
  }
  return text;
}
}

const std::vector<UiLanguageEntry>& uiLanguages()
{
  static const std::vector<UiLanguageEntry> languages{
    {kEnglishLanguage, "setup.language_english", englishUiDictionary},
    {kPolishLanguage, "setup.language_polish", polishUiDictionary},
  };
  return languages;
}

size_t uiLanguageIndex(UiLanguage language)
{
  const auto& languages = uiLanguages();
  const auto found = std::find_if(languages.begin(), languages.end(),
      [&](const UiLanguageEntry& entry) { return entry.id == language; });
  return found == languages.end() ? 0 : static_cast<size_t>(found - languages.begin());
}

UiLanguage uiLanguageAt(size_t index)
{
  const auto& languages = uiLanguages();
  return languages.empty() ? kEnglishLanguage : languages[index % languages.size()].id;
}

std::vector<std::string_view> uiTranslationKeys()
{
  std::vector<std::string_view> keys;
  keys.reserve(englishUiDictionary().size());
  for (const auto& entry : englishUiDictionary()) keys.push_back(entry.first);
  std::sort(keys.begin(), keys.end());
  return keys;
}

std::string uiText(UiLanguage language, std::string_view key)
{
  const auto& english = englishUiDictionary();
  const auto& languages = uiLanguages();
  const auto found = std::find_if(languages.begin(), languages.end(),
      [&](const UiLanguageEntry& entry) { return entry.id == language; });
  return found == languages.end() || found->id == kEnglishLanguage
      ? uiLookupWithFallback(english, english, key)
      : uiLookupWithFallback(found->dictionary(), english, key);
}

std::string uiLookupWithFallback(const UiTextDictionary& selected,
                                 const UiTextDictionary& english, std::string_view key)
{
  const auto translated = selected.find(key);
  if (translated != selected.end() && !translated->second.empty())
    return std::string(translated->second);
  const auto fallback = english.find(key);
  return fallback == english.end() ? std::string(key) : std::string(fallback->second);
}

std::string uiFormat(UiLanguage language, std::string_view key, UiTextArguments arguments)
{
  return substitute(uiText(language, key), arguments);
}

std::string uiTranslateKnownEnglish(UiLanguage language, std::string_view english_text)
{
  if (language == kEnglishLanguage) return std::string(english_text);
  for (const auto& [key, source] : englishUiDictionary()) {
    const size_t open = source.find('{');
    if (open == std::string_view::npos) {
      if (source == english_text) return uiText(language, key);
      continue;
    }
    const size_t close = source.find('}', open + 1);
    if (close == std::string_view::npos) continue;
    const std::string_view prefix = source.substr(0, open);
    const std::string_view suffix = source.substr(close + 1);
    if (english_text.substr(0, prefix.size()) != prefix ||
        english_text.substr(english_text.size() >= suffix.size() ? english_text.size() - suffix.size() : 0) != suffix ||
        english_text.size() < prefix.size() + suffix.size()) continue;
    const auto value = english_text.substr(prefix.size(), english_text.size() - prefix.size() - suffix.size());
    const auto translated = uiText(language, key);
    return substitute(translated, {{source.substr(open + 1, close - open - 1), value}});
  }
  return std::string(english_text);
}

std::string uiDisplaySender(UiLanguage language, std::string_view sender,
                            bool outgoing, bool direct_message)
{
  if (sender.empty() || (outgoing && sender == "You") ||
      (!outgoing && !direct_message && sender == "Channel"))
    return uiText(language, outgoing ? "message.you" : "message.channel");
  return std::string(sender);
}

bool uiDictionariesHaveSameKeys()
{
  const auto& english = englishUiDictionary();
  for (const auto& language : uiLanguages()) {
    const auto& dictionary = language.dictionary();
    if (dictionary.size() != english.size()) return false;
    if (!std::all_of(english.begin(), english.end(), [&](const auto& entry) {
          return dictionary.find(entry.first) != dictionary.end();
        })) return false;
  }
  return true;
}

}  // namespace meshcore_linux
