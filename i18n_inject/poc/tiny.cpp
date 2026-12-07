#include <windows.h>
extern "C" __declspec(dllexport) int AddOne(int x) { return x + 1; }
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) { return TRUE; }
