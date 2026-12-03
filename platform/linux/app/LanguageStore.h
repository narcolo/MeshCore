#pragma once

#include "UiLocalization.h"

#include <string>

namespace meshcore_linux {

class LanguageStore {
 public:
  explicit LanguageStore(std::string path = {});
  UiLanguage load() const;
  bool save(UiLanguage language, std::string& error) const;
  const std::string& path() const { return path_; }

 private:
  std::string path_;
};

}  // namespace meshcore_linux
