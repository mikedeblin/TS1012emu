// Claude (2026-11-18): подключается ПРИНУДИТЕЛЬНО и только к vstgui/.../win32directcomposition.cpp при сборке MinGW.
// ЧТО ДЕЛАЕТ: объявляет IDCompositionVisual3 (в dcomp.h MinGW-w64 11 его нет) с НЕСУЩЕСТВУЮЩИМ идентификатором.
// ПОЧЕМУ так: VSTGUI запрашивает этот интерфейс через QueryInterface только чтобы менять прозрачность слоёв
//   (и подсветку отладочной перерисовки). С выдуманным GUID Windows всегда отвечает E_NOINTERFACE, VSTGUI
//   этот код пропускает, методы ни разу не вызываются. Панели TS-10 прозрачность слоёв не нужна.
// ЧТО ОТКЛОНИЛИ: описать настоящий интерфейс вручную — порядок методов в таблице COM должен совпасть с
//   Windows SDK байт в байт (у MSVC перегрузки идут в обратном порядке), ошибка = падение DAW.
#pragma once
#include <windows.h>
#include <dcomp.h>
struct IDCompositionVisual3 : public IUnknown
{
	virtual HRESULT STDMETHODCALLTYPE SetOpacity (IDCompositionAnimation* animation) = 0;
	virtual HRESULT STDMETHODCALLTYPE SetOpacity (float opacity) = 0;
};
__CRT_UUID_DECL (IDCompositionVisual3, 0x7d5c0a11, 0x3e2b, 0x4c6d, 0x9f, 0x10, 0x5a, 0x7e, 0x21, 0x0b, 0x7c, 0xee);
