#include "../platform/linux/app/KeyboardLayoutStore.h"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>

using namespace meshcore_linux;

int main()
{
  const auto root = std::filesystem::temp_directory_path() / "meshcore-keyboard-layout-test";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root);
  const auto path = root / "keyboard-layout";
  KeyboardLayoutStore store(path.string());
  assert(store.load() == KeyboardLayout::US);
  std::string error;
  assert(store.save(KeyboardLayout::PolishProgrammer, error));
  assert(error.empty() && store.load() == KeyboardLayout::PolishProgrammer);
  KeyboardLayoutStore reloaded(path.string());
  assert(reloaded.load() == KeyboardLayout::PolishProgrammer);
  {
    std::ifstream input(path);
    std::string value;
    input >> value;
    assert(value == "pl-programisty");
  }
  assert(store.save(KeyboardLayout::US, error));
  assert(store.load() == KeyboardLayout::US);
  std::filesystem::remove_all(root);
}
