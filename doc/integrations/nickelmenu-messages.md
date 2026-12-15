# Экранные сообщения NickelMenu Qt 5

Перевод включается только при `ApplicationPreferences/CurrentLocale` со значением `ru`, `ru_RU` или `ru-RU` в `.kobo/Kobo/Kobo eReader.conf` (регистр и крайние пробелы не учитываются). В остальных случаях остаются исходные английские строки. Основа — `pgaskin/NickelMenu v0.6.0` с патчами Kobrowse.

| Исходник | Русский перевод / решение |
|---|---|
| `Shutting down...` | Убрано. Штатный экран Kobo «Выключено» остаётся. |
| `Rebooting...` | Перезагрузка… |
| `enabled <setting>` / `disabled <setting>` | Настройка включена: `<setting>` / Настройка выключена: `<setting>` |
| `Successfully started process with PID %lu.` | Процесс запущен (PID %lu). |
| `Bluetooth is on.` / `Bluetooth is off.` | Bluetooth включён. / Bluetooth выключен. |
| `Bluetooth turned on.` / `Bluetooth turned off.` | Bluetooth включён. / Bluetooth выключен. |
| `Bluetooth scan initiated.` | Начат поиск устройств Bluetooth. |
| `Config Error` (пункт меню) | Ошибка конфигурации |
| `Failed to get menu items (this might be a bug).` | Не удалось получить пункты меню (возможна ошибка NickelMenu). |
| `Failed to allocate memory for menu.` | Не удалось выделить память для меню. |
| `Failed to allocate memory for menu item.` | Не удалось выделить память для пункта меню. |
| `Could not attach touch event handlers to menu item (this is a bug).` | Не удалось подключить обработчики касаний для пункта меню (ошибка NickelMenu). |
| `Could not find required NickelTouchMenu and MenuTextItem symbols for generating menu (this is a bug).` | Не удалось найти необходимые компоненты NickelTouchMenu и MenuTextItem для создания меню (ошибка NickelMenu). |
| `Could not find required SelectionMenuView and SelectionMenuController symbols for adding selection menu items (this is a bug).` | Не удалось найти необходимые компоненты SelectionMenuView и SelectionMenuController для добавления пунктов меню выделения (ошибка NickelMenu). |
| `failed to create uninstall flag: …` | Не удалось создать метку удаления: … |

## Динамические сообщения

- `dbg_msg` и `dbg_toast` показывают текст из конфигурации; `cmd_output` в режиме с выводом показывает ответ команды. Переводить их нужно в конфигурации или скрипте, не в NickelMenu.
- Диалог ошибки действия показывает диагностический текст (`nm_err`): неизвестное действие или настройка, неверный URL, тайм-аут, ошибка запуска процесса, ошибка обращения к интерфейсу прошивки и т. п. Пункт `Config Error` показывает подробности разбора конфигурации. Для локализации лучше перевести шаблоны сообщений, оставив имена команд, параметры, пути, коды и системные подробности без изменений.
- Названия пользовательских пунктов берутся из конфигурации. Штатный экран выключения, системные диалоги и их кнопки принадлежат Kobo, не NickelMenu.
