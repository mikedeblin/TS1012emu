// Claude (2026-11-16): окно плагина — панель TS-12: сегментный дисплей 2x40, кнопки и лампочки
//   в той же раскладке, что на живом синте (по фото Mike), слайдеры Volume и Data Entry
// ПОЧЕМУ рисуем сами (CView + CDrawContext): дисплей — 14-сегментный VFD, обычный шрифт так не выглядит;
//   символы берём из таблицы сегментов (как в MAME), раскладку легко поправить кодом.
#pragma once
#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/vstgui.h"
#include "ts_plugin.h"

namespace Ts10Vst {

class PanelView;

class Editor : public VSTGUIEditor {
public:
    explicit Editor(Plugin *p);
    bool PLUGIN_API open(void *parent, const VSTGUI::PlatformType &type) SMTG_OVERRIDE;
    void PLUGIN_API close() SMTG_OVERRIDE;
    // Claude (2026-11-18): ширина 1500 → 1450: группы кнопок справа встали вплотную к дисплею (Mike: «не прижимать
    //   вправо, лучше плагин уменьшить»), справа поле 24 px как слева
    static constexpr int W = 1450, H = 360;

    // Арч (27.11.2026): РУЧНОЙ МАСШТАБ ПАНЕЛИ (просьба Майка: «потянул за угол — изменила размер»;
    //   автозум «под разрешение» Майк отверг). Разрешаем хосту ресайзить окно (можно тянуть и рамку
    //   окна хоста, не только ручку в панели): canResize→kCanResize, хост зовёт onSize с желаемым
    //   размером, мы переводим ширину в зум и отвечаем resizeView'ом (снап по кратным пропорции).
    //   checkSizeConstraint ограничивает коридор 0.6..3.0, чтобы хост не давал невозможное.
    //   Панель векторная — setZoom перерисовывает глифы крупнее, это не растяжка битмапа.
    Steinberg::tresult PLUGIN_API canResize() SMTG_OVERRIDE { return Steinberg::kResultTrue; }
    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect *newSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect *rect) SMTG_OVERRIDE;
    // Панель дергает это во время перетаскивания «ручки» в правом нижнем углу.
    void apply_zoom(double z, bool notify_host);
private:
    Plugin *plug;
    PanelView *panel = nullptr;
    VSTGUI::SharedPointer<VSTGUI::CVSTGUITimer> timer;
};

} // namespace Ts10Vst
