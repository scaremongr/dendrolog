#ifndef PANELFLASH_H
#define PANELFLASH_H

class QWidget;

// ============================================================================
// PanelFlash — короткая подсветка панели, к которой привёл щелчок (U-46: чип
// тулбара Filters открывает панель-виновника и показывает, где она).
//
// Поверх виджета — прозрачный для мыши дочерний слой с рамкой цвета
// Highlight текущей палитры (рисуется на каждый кадр), на kDurationMs.
// Состояние видно сразу, без ожидания таймера: свойство виджета
// kProperty («panelFlash») = true, пока подсветка идёт, — его проверяют
// тесты. Повторная подсветка продлевает текущую.
// ============================================================================
namespace PanelFlash {

constexpr int kDurationMs = 1200;
inline constexpr const char* kProperty = "panelFlash";

void flash(QWidget* target);
bool isFlashing(const QWidget* target);

} // namespace PanelFlash

#endif // PANELFLASH_H
