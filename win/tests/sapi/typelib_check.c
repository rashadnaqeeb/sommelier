/* Walk a type library the way pywin32's makepy does and report every call that fails.
   Usage: typelib_check.exe            (the registered SpeechLib 5.4)
          typelib_check.exe <file.tlb> (a type library file)
   Also prints every parameter default whose VARIANT type is unusual: pywin32's makepy cannot convert a
   VT_VARIANT default, which is what broke accessible_output2 games under Wine (CLAUDE.md, SAPI). */
#define COBJMACROS
#include <windows.h>
#include <oleauto.h>
#include <stdio.h>

static const GUID LIBID_SpeechLib = { 0xc866ca3a, 0x32f7, 0x11d2, { 0x96, 0x02, 0x00, 0xc0, 0x4f, 0x8e, 0xe6, 0x28 } };
static int failures;

static void fail(const char *what, BSTR type, int idx, HRESULT hr)
{
  failures++;
  printf("FAIL %-22s %ls #%d: %#lx\n", what, type, idx, hr);
}

/* makepy follows VT_PTR / VT_USERDEFINED to the referenced type info (build.py _ResolveType). */
static void resolve(ITypeInfo *ti, TYPEDESC *td, BSTR owner, int idx)
{
  while (td->vt == VT_PTR || td->vt == VT_SAFEARRAY) td = td->lptdesc;
  if (td->vt != VT_USERDEFINED) return;
  ITypeInfo *ref = NULL;
  HRESULT hr = ITypeInfo_GetRefTypeInfo(ti, td->hreftype, &ref);
  if (FAILED(hr)) { fail("GetRefTypeInfo(param)", owner, idx, hr); return; }
  TYPEATTR *ta = NULL;
  hr = ITypeInfo_GetTypeAttr(ref, &ta);
  if (FAILED(hr)) fail("ref GetTypeAttr", owner, idx, hr);
  else ITypeInfo_ReleaseTypeAttr(ref, ta);
  ITypeLib *lib = NULL;
  UINT li;
  hr = ITypeInfo_GetContainingTypeLib(ref, &lib, &li);
  if (FAILED(hr)) fail("ref GetContainingTypeLib", owner, idx, hr);
  else ITypeLib_Release(lib);
  ITypeInfo_Release(ref);
}

static void walk(ITypeInfo *ti, BSTR name, int depth)
{
  TYPEATTR *ta = NULL;
  HRESULT hr = ITypeInfo_GetTypeAttr(ti, &ta);
  if (FAILED(hr)) { fail("GetTypeAttr", name, -1, hr); return; }
  if (depth == 0)
    printf("%-34ls kind=%d funcs=%d vars=%d impl=%d flags=%#x\n", name, ta->typekind, ta->cFuncs, ta->cVars,
           ta->cImplTypes, ta->wTypeFlags);
  for (int f = 0; f < ta->cFuncs; f++) {
    FUNCDESC *fd = NULL;
    hr = ITypeInfo_GetFuncDesc(ti, f, &fd);
    if (FAILED(hr)) { fail("GetFuncDesc", name, f, hr); continue; }
    BSTR names[32];
    UINT got = 0;
    hr = ITypeInfo_GetNames(ti, fd->memid, names, 32, &got);
    if (FAILED(hr)) fail("GetNames", name, f, hr);
    BSTR doc = NULL;
    hr = ITypeInfo_GetDocumentation(ti, fd->memid, &doc, NULL, NULL, NULL);
    if (FAILED(hr)) fail("GetDocumentation(func)", name, f, hr);
    SysFreeString(doc);
    for (int p = 0; p < fd->cParams; p++) {
      resolve(ti, &fd->lprgelemdescParam[p].tdesc, name, f);
      PARAMDESC *pd = &fd->lprgelemdescParam[p].paramdesc;
      if ((pd->wParamFlags & PARAMFLAG_FHASDEFAULT) && pd->pparamdescex) {
        VARTYPE dvt = V_VT(&pd->pparamdescex->varDefaultValue);
        if (dvt != VT_I4 && dvt != VT_BSTR && dvt != VT_BOOL && dvt != VT_I2 && dvt != VT_UI4 && dvt != VT_R4)
          printf("ODD DEFAULT %ls func %d (%ls) param %d: param vt=%d default vt=%#x\n", name, f,
                 got ? names[0] : L"?", p, fd->lprgelemdescParam[p].tdesc.vt, dvt);
      }
    }
    resolve(ti, &fd->elemdescFunc.tdesc, name, f);
    for (UINT i = 0; i < got; i++) SysFreeString(names[i]);
    ITypeInfo_ReleaseFuncDesc(ti, fd);
  }
  for (int v = 0; v < ta->cVars; v++) {
    VARDESC *vd = NULL;
    hr = ITypeInfo_GetVarDesc(ti, v, &vd);
    if (FAILED(hr)) { fail("GetVarDesc", name, v, hr); continue; }
    ITypeInfo_ReleaseVarDesc(ti, vd);
  }
  for (int i = 0; i < ta->cImplTypes; i++) {
    HREFTYPE h;
    ITypeInfo *base = NULL;
    hr = ITypeInfo_GetRefTypeOfImplType(ti, i, &h);
    if (FAILED(hr)) { fail("GetRefTypeOfImplType", name, i, hr); continue; }
    hr = ITypeInfo_GetRefTypeInfo(ti, h, &base);
    if (FAILED(hr)) { fail("GetRefTypeInfo(impl)", name, i, hr); continue; }
    INT flags;
    if (ta->typekind == TKIND_COCLASS) ITypeInfo_GetImplTypeFlags(ti, i, &flags);
    ITypeInfo_Release(base);
  }
  /* A dual interface: makepy also asks for the vtable half (GetRefTypeOfImplType(-1)). */
  if (ta->typekind == TKIND_DISPATCH && (ta->wTypeFlags & TYPEFLAG_FDUAL)) {
    HREFTYPE h;
    ITypeInfo *vt = NULL;
    hr = ITypeInfo_GetRefTypeOfImplType(ti, -1, &h);
    if (FAILED(hr)) fail("GetRefTypeOfImplType(-1)", name, -1, hr);
    else if (FAILED(hr = ITypeInfo_GetRefTypeInfo(ti, h, &vt))) fail("GetRefTypeInfo(-1)", name, -1, hr);
    else { if (depth == 0) walk(vt, name, 1); ITypeInfo_Release(vt); }
  }
  ITypeInfo_ReleaseTypeAttr(ti, ta);
}

int wmain(int argc, WCHAR **argv)
{
  CoInitialize(NULL);
  ITypeLib *lib = NULL;
  HRESULT hr = argc > 1 ? LoadTypeLibEx(argv[1], REGKIND_NONE, &lib) : LoadRegTypeLib(&LIBID_SpeechLib, 5, 4, 0, &lib);
  if (FAILED(hr)) { printf("load: %#lx\n", hr); return 1; }
  UINT n = ITypeLib_GetTypeInfoCount(lib);
  printf("%u type infos\n", n);
  for (UINT i = 0; i < n; i++) {
    ITypeInfo *ti = NULL;
    BSTR name = NULL;
    ITypeLib_GetDocumentation(lib, i, &name, NULL, NULL, NULL);
    hr = ITypeLib_GetTypeInfo(lib, i, &ti);
    if (FAILED(hr)) { fail("GetTypeInfo", name, i, hr); SysFreeString(name); continue; }
    walk(ti, name, 0);
    ITypeInfo_Release(ti);
    SysFreeString(name);
  }
  printf("%d failures\n", failures);
  return 0;
}
