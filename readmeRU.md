<h4 align="center"><a href="/readme.md">English</a> | <a href="/readmeRU.md">Русский</a></h4>

<p align="center"><img src="/docs/images/logo.png" width="200"></p>
<h1 align="center"><b>GTASaCraft</b></h1>
<h4 align="center">Играй в GTA San Andreas за игрока из Minecraft</h4>
<p align="center">
    <a href="https://github.com/IvanSobolev/GTASaCraft/releases">
        <img alt="Последняя версия" src="https://img.shields.io/github/v/release/IvanSobolev/GTASaCraft?label=tag&color=64B5F6&style=flat">
    </a>
    <a href="https://github.com/IvanSobolev/GTASaCraft/">
        <img alt="Звезды" src="https://img.shields.io/github/stars/IvanSobolev/GTASaCraft?color=4B95DE&style=flat">
    </a>
    <a href="https://github.com/IvanSobolev/GTASaCraft/">
        <img alt="Форки" src="https://img.shields.io/github/forks/IvanSobolev/GTASaCraft?color=4B95DE&style=flat">
    </a>
    <a href="/LICENSE">
        <img src="https://img.shields.io/badge/license-MIT-2B6DBE.svg?style=flat">
    </a>
</p>
<h4 align="center"><a href="/CHANGELOG.md">История изменений</a> | <a href="/docs/DESIGN.md">Как это работает</a></h4>

## О проекте

GTASaCraft переносит Стива в GTA San Andreas. Ты двигаешься с физикой Minecraft, носишь его инвентарь, ставишь блоки и перекапываешь Лос-Сантос, а миссии, трафик и полиция GTA живут своей жизнью.

Ни одна из игр не переписана. Minecraft скрыто работает в фоне и отвечает за игрока, предметы и блоки. GTA отвечает за свой мир и рисует всю картинку. Плагин для GTA и мод для Minecraft обмениваются данными через общую память.

Проект — форк [SkyCraft](https://github.com/chasmlol/SkyCraft) от chasmlol, который делает то же самое для Skyrim. Половина для Minecraft взята оттуда и доработана под GTA, половина для GTA написана для этого проекта. Мод создан для [YouTube-видео](https://youtu.be/PkNE0gQ7Ei8).

**Это ранняя версия: возможны баги, делай копии сохранений. Ветка по умолчанию содержит стабильную версию проекта.**

## Скриншоты (v0.1.0)

<p align="center">
    <img src="/docs/images/steve-grove-street.jpg">
</p>
<p align="center">
    <img src="/docs/images/digging.jpg" width="49%">
    <img src="/docs/images/train.jpg" width="49%">
</p>

## Возможности

- Движение, здоровье, голод, инвентарь и крафт из Minecraft в San Andreas.
- Стив вместо Си-Джея везде: от третьего лица, в транспорте и в катсценах.
- Блоки можно ставить где угодно. Машины в них врезаются, а пешеходы и трафик их объезжают.
- Землю и дороги GTA можно копать. Машины и пешеходы падают в ямы, а под землёй есть руды.
- С пешеходами и полицией можно драться оружием Minecraft, за преступления дают звёзды розыска.
- Ночью появляются монстры Minecraft, и персонажи GTA с ними сражаются.
- Оружие GTA превращается в предметы Minecraft: кастет становится мечом, дробовик — арбалетом с тройным выстрелом. Бронежилет становится нагрудником, а обед в ресторане — едой.
- У каждого слота сохранения GTA своя копия мира Minecraft.
- Поезда сходят с раскопанных рельсов, пробивают обычные блоки и тормозят перед бедроком.
- Работают Незер и Энд, в порталы можно заезжать на транспорте. Портал в Энд находится у Зоны 69.
- Источники света Minecraft освещают улицы GTA, а фары и взрывы GTA освещают блоки.

## Требования для запуска

- **GTA San Andreas 1.0 US** для ПК. Другие версии, включая Definitive Edition, не поддерживаются.
- ASI Loader, например [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) (32-битный).
- Аккаунт Microsoft с купленной **Minecraft: Java Edition**.
- 64-битная Windows, около 3 ГБ свободной оперативной памяти и 1,5 ГБ на диске для Minecraft.

## Установка

1. Скачай `GTASaCraft-<версия>.zip` из раздела [Releases](https://github.com/IvanSobolev/GTASaCraft/releases).
2. Распакуй его в папку GTA San Andreas так, чтобы `GtaCraft.asi` лежал рядом с `.exe` игры.
3. Запусти GTA. В первый раз откроется окно Prism Launcher: войди в аккаунт Microsoft и вернись в игру. Minecraft 26.3 и Java скачаются сами.
4. Дальше Minecraft будет запускаться и закрываться вместе с GTA.

Чтобы удалить мод, удали `GtaCraft.asi`, `GtaCraft.ini` и папку `GtaCraft`. Minecraft, вход в аккаунт и миры Minecraft лежат в `%LOCALAPPDATA%\GTASaCraft`: если удалить эту папку, они тоже удалятся.

Если что-то не работает, загляни в `GtaCraft.log` в папке GTA. Настройки лежат в `GtaCraft.ini`.

## Управление

Большинство клавиш работает как в Minecraft. Исключения:

| Клавиша | Действие |
|---|---|
| `G` | Сесть в ближайший транспорт (`Shift + G` — пассажиром) |
| `F` / `Enter` | Выйти из транспорта |
| `Tab` | Ответить на звонок |
| `Esc` | Меню GTA или закрыть экран Minecraft |
| `O` | Меню Minecraft |
| `F10` | Показать или скрыть отладочный текст |
| `F11` | Выключить или включить мод (играть за Си-Джея) |

## Инструкция по сборке

Понадобятся **Visual Studio 2026** (разработка классических приложений на C++), **JDK 25** и Git.

1. Склонируй репозиторий и SDK для GTA:
```bat
git clone https://github.com/IvanSobolev/GTASaCraft.git
cd GTASaCraft
git submodule update --init gta/plugin-sdk
```
2. Собери обе половины и упакуй их в `dist\`:
```bat
powershell -ExecutionPolicy Bypass -File tools\package.ps1
```

Чтобы собрать только плагин для GTA, запусти `gta\build.bat`. Чтобы собрать только мод для Minecraft, запусти `gradlew build` в папке `fabric`. Первая сборка дольше: вместе с плагином собирается plugin-sdk.

| Папка | Что внутри |
|---|---|
| `gta/` | Плагин для GTA San Andreas (C++) |
| `fabric/` | Мод для Minecraft (Java, Fabric) |
| `protocol/` | Структура общей памяти для обеих половин |
| `tools/` | Упаковка и инструменты для тестов |

## Участие в разработке

GTASaCraft приветствует большинство пулл-реквестов, если они соответствуют [правилам участия](/.github/CONTRIBUTING.md).

## Лицензия

GTASaCraft — свободное ПО под [лицензией MIT](/LICENSE): его можно использовать, изучать, изменять и распространять, сохраняя указание авторства. Лицензии использованных библиотек перечислены в [THIRD-PARTY-NOTICES.md](/THIRD-PARTY-NOTICES.md).

Это фанатский проект. Он не связан с Rockstar Games, Take-Two, Mojang и Microsoft и не содержит файлов ни одной из игр.
