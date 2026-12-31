# GiraffaDesktop

Графическая сессия Nomad: композитор с рабочим столом (`display/`), общие библиотеки (`shared/`, `toolkit/`) и программы (`examples/`). Это форк настольной оболочки GiraffaDesktop для Linux. История форка сохранена с самого начала. В дереве системы ([nomad-src](https://github.com/sergeyvolkovich089-blip/nomad-src)) этот репозиторий лежит подмодулем `giraffa/`, команды ниже выполняются из корня того дерева.

Как рабочий стол устроен на Nomad, что готово и чего ещё нет — в [DISPLAY.md](https://github.com/sergeyvolkovich089-blip/nomad-src/blob/main/share/doc/DISPLAY.md), §11. Общий план самого проекта — в [docs/PROJECT_PLAN.md](docs/PROJECT_PLAN.md).

## Сборка

Рабочий стол — порт `giraffa` ([recipe.toml](https://github.com/sergeyvolkovich089-blip/nomad-ports/blob/main/giraffa/recipe.toml)). Он попадает в профиль `desktop`, отдельно его собирает эта команда:

```sh
python3 scripts/build.py port giraffa
```

Пяти чужих библиотек (HarfBuzz, litehtml, NanoVG, libwebp, FlatBuffers) в дереве нет: сборка один раз скачивает их по версиям, закреплённым в рецепте. CMake находит их через `GIRAFFA_EXTERN_DIR`. LunaSVG и Vulkan-бэкенд NanoVG лежат в `extern/`.

Тесты идут на машине сборки. Нужны заголовки Wayland и Vulkan:

```sh
giraffa/tools/ci.sh          # сборка в out/giraffa-host и ctest
giraffa/tools/ci.sh --full   # ещё раз, с ASan и UBSan
```

## Изменения из исходного проекта

У форка и исходного GiraffaDesktop общая история, поэтому новое из исходного проекта приходит обычным слиянием, здесь же:

```sh
git fetch ПУТЬ/К/GiraffaDesktop ascetic-shell
git merge FETCH_HEAD
```

Каталогов `extern/boost` и `extern/fontconfig-2.16.0` и подмодулей исходного проекта здесь нет. Если слияние предложит их вернуть или обновить, удалите их, а новую версию библиотеки впишите в рецепт.
