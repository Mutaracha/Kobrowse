# NickelMenu v1.1 с прямыми кнопками (Qt 5)

Патч добавляет до четырёх настраиваемых кнопок в нижнюю панель Kobo с прошивкой **4.23.15505 и новее в ветке 4.x**. Новые кнопки по умолчанию выключены. Штатные кнопки и «Опции» не заменяются. Код Qt 6 не включён.

## Пример: отдельная кнопка «Файлы»

1. Скопируйте из артефакта `.kobo/KoboRoot.tgz` и `.adds/nm/.brow.png` на Kobo по тем же путям.
2. Убедитесь, что установлен Kobrowse. Пункт «Файлы» в меню «Опции» необязателен для прямой кнопки.
3. Создайте `.adds/nm/direct-tabs` или добавьте в существующий конфиг:

   ```text
   experimental:menu_main_15505_direct_1_enabled:1
   experimental:menu_main_15505_direct_1_action:cmd_spawn:quiet:touch /tmp/kobrowse.open
   experimental:menu_main_15505_direct_1_label:Файлы
   experimental:menu_main_15505_direct_1_icon:/mnt/onboard/.adds/nm/.brow.png
   ```

4. Безопасно извлеките Kobo и дождитесь установки. При дальнейшем изменении конфига перезапустите Kobo.

`action:cmd_spawn:quiet:touch /tmp/kobrowse.open` не зависит от `.adds/nm/kobrowse`. Если указан `action`, `item` не используется. Без `action` старый вариант `item` по-прежнему ссылается на единственный существующий пункт `main`. `label` задаёт другую подпись кнопки, `icon_active` — другую активную иконку. Для других кнопок используйте `direct_2`–`direct_4`. Чтобы скрыть кнопку, замените её `enabled:1` на `enabled:0` и перезапустите устройство.

Сборка: `bash scripts/build-nickelmenu-qt5.sh`. Скрипт применяет `qt5-direct-tabs.patch` и исправление KFMon IPC `upstream-bc799eb-kfmon.patch` к закреплённому v1.1. [Подробности установки и возврата](../../doc/integrations/nickelmenu-qt5.md).

Значение `action` имеет тот же формат `действие:аргумент`, что и хвост `menu_item`. Например, отдельная кнопка выключения без пункта меню:

```text
experimental:menu_main_15505_direct_2_enabled:1
experimental:menu_main_15505_direct_2_action:power:shutdown
experimental:menu_main_15505_direct_2_label:Выключить
```

Кнопка **выключает Kobo сразу**. При необходимости задайте `direct_2_icon` с путём к своей иконке. Специальных действий для Kobrowse нет. После `_action` ставьте одно двоеточие перед именем действия. В конфиге используйте обычный путь `/tmp/kobrowse.open`, без Markdown-разметки. Пункт в «Опциях» задаётся отдельно обычной строкой `menu_item`, которую этот пакет не устанавливает.
