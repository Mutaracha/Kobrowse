# Сборка и CI

- [Требования и команды](../../AGENTS.md#build-checks-and-ci) — локальные тесты и CI.
- [Происхождение артефакта](build-provenance.md) — закреплённый SDK, проверка пакета и `build-info.json`.
- [Карта проверок на хосте](verification-matrix.md) — соответствие автоматических тестов сценариям.
- [Установка готового пакета](../../README.md#установка). Действующие ручные сценарии — в [чек-листе Kobo](../../tests/DEVICE-CHECKLIST.md).

## Собрать пакет

Из корня репозитория, с Docker или настроенным совместимым движком и Qt 5 `lrelease` (в Debian/Ubuntu — `qttools5-dev-tools`):

```sh
git submodule update --init --recursive
bash scripts/build-kobo.sh
```

Результат — `build/KoboRoot.tgz` и `build/build-info.json`. Для установки нужен только архив; JSON содержит ревизии и контрольные суммы. Не используйте `make package` как замену проверенной сборке. CI выполняет ту же кросс-сборку после хост-тестов.
