/* Does Wine's CoCreateInstance honour TreatAs? Asks SpVoice for ISpStream, which only works when SpVoice's
   CLSID has a TreatAs key pointing at SpStream, set by hand. */
#define COBJMACROS
#include <windows.h>
#include <stdio.h>
static const GUID CLSID_SpVoice_ = {0x96749377,0x3391,0x11d2,{0x9e,0xe3,0x00,0xc0,0x4f,0x79,0x73,0x96}};
static const GUID IID_ISpStream_ = {0x12e3cca9,0x7518,0x44c5,{0xa5,0xe7,0xba,0x5a,0x79,0xcb,0x92,0x9e}};
int main(void)
{
  CoInitialize(NULL);
  IUnknown *u = NULL;
  HRESULT hr = CoCreateInstance(&CLSID_SpVoice_, NULL, CLSCTX_ALL, &IID_ISpStream_, (void **)&u);
  printf("SpVoice as ISpStream: %#lx (ok means TreatAs took effect)\n", hr);
  if (u) IUnknown_Release(u);
  return 0;
}
