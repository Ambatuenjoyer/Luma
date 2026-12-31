#include "../menu/main.cpp"
#include <cassert>
int main() {
  wchar_t dir[MAX_PATH];
  assert(GetTempPathW(MAX_PATH, dir));
  auto base = std::wstring(dir) + L"Luma-folder-test-" + std::to_wstring(GetCurrentProcessId());
  assert(CreateDirectoryW(base.c_str(), nullptr));
  std::wstring first, second, unused;
  assert(make_folder(base, first) == ERROR_SUCCESS);
  assert(first == base + L"\\New folder");
  assert(make_folder(base + L"\\", second) == ERROR_SUCCESS);
  assert(second == base + L"\\New folder (2)");
  assert(make_folder(base + L"\\missing", unused) == ERROR_PATH_NOT_FOUND);
  assert(make_folder(L"", unused) == ERROR_PATH_NOT_FOUND);
  assert(RemoveDirectoryW(second.c_str()));
  assert(RemoveDirectoryW(first.c_str()));
  assert(RemoveDirectoryW(base.c_str()));
  puts("Folder creation, collisions and error handling passed");
}
