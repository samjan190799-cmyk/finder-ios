# Искатель

iOS-приложение (iPhone, iOS 16+): ищет через камеру потерянную мелочь — по списку, рисунку или образцу. Кадры обрабатываются на телефоне и никуда не отправляются.

## Установка без Mac (Windows)

1. Создайте репозиторий на GitHub и загрузите в него содержимое этой папки, включая скрытую `.github`.
2. Вкладка **Actions** → «Сборка iOS». Когда сборка завершится, скачайте **Finder-ipa** и распакуйте: внутри `Finder.ipa`.
3. Установите `Finder.ipa` на iPhone по кабелю программой для установки с вашим Apple ID, например Sideloadly.
4. На iPhone: Настройки → Конфиденциальность и безопасность → Режим разработчика → включить. Затем Настройки → Основные → VPN и управление устройством → доверять своему Apple ID.

С бесплатным Apple ID приложение работает 7 дней, потом его ставят заново. Для TestFlight и App Store нужна платная подписка Apple Developer Program.

## Установка с Mac

Откройте `Finder.xcodeproj`, в Signing & Capabilities выберите свою команду и смените Bundle Identifier на свой, подключите iPhone, нажмите Run.

## Устройство

- `FinderCore.c` — распознавание; проверка: `clang -O2 -IFinder Tests/core_test.c Finder/FinderCore.c -lm -o /tmp/t && /tmp/t`
- `Scanner.swift` — кадры и слежение за находками, `Camera.swift` — камера, `FinderModel.swift` — состояние
- `ContentView.swift`, `DrawView.swift` — экраны, `Shapes.swift` — силуэты предметов
