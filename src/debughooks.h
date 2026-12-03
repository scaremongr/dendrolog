#pragma once

// Env-хуки проверки (M-5): то, что включается переменной окружения и в
// обычных запусках недостижимо. Окно только зовёт их — само в них ничего не
// знает.
//
//   DENDRO_UI_TRACE=<файл>      — таймер 100 мс пишет монотонные метки
//                                  времени; разрывы между соседними метками =
//                                  фризы event loop (startUiTrace).
//   DENDRO_BASELINE_DUMP=<каталог> — после загрузки первого файла фиксированная
//                                  серия фильтров над моделью вкладки, дамп
//                                  baseline.json / baseline_view.txt и выход
//                                  из приложения (maybeStartBaselineDump).
//
// Базлайн пользуется только стабильным API модели (rowCount / data / сеттеры
// фильтров), поэтому не зависит от способа хранения записей: байтовый эталон
// при рефакторингах хранилища и сравним между бэкендами (на индексном midLen —
// оценка, из сравнения исключается). Серию гоняет runBaselineDump — без окна и
// без выхода, его зовёт тест `baseline_dump`.

#include <QString>

#include <functional>

class LogModel;
class QObject;

namespace DebugHooks {

// DENDRO_UI_TRACE: файл и таймер — дети owner. Переменной нет или файл не
// открылся — ничего.
void startUiTrace(QObject* owner);

// Серия фильтров над model и дамп в outDir; done — после записи файлов (ровно
// один раз). Каждый сеттер фильтра завершается ровно одним modelFiltered
// (синхронно или из фонового джоба), шаги чередуются «мутация → сигнал».
// Модель должна быть загружена; фильтров на ней быть не должно.
void runBaselineDump(LogModel* model, const QString& outDir, std::function<void()> done);

// DENDRO_BASELINE_DUMP: первый вызов с моделью при заданной переменной
// запускает runBaselineDump и по его концу завершает приложение
// (QCoreApplication::quit); дальше — ничего. Зовётся по окончании разбора
// файла.
void maybeStartBaselineDump(LogModel* model);

} // namespace DebugHooks
