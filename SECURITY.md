# Security · Безопасность

## Reporting a vulnerability

Please do not open a public issue. Use the
[private report form](https://github.com/AfterColour/lyra-browser/security/advisories/new) instead: only you
and the maintainers see the report. It is for Lyra for Windows and Lyra for Android alike. You need a
GitHub account.

What helps:

- the version of Lyra (Settings → About) and of the system;
- what an attacker can do, and what the user has to do for it (open a page, press something, nothing);
- the steps, or a small page that shows the problem;
- whether other browsers have it too, Safari above all: Lyra shares its engine.

Leave out real passwords, keys and other people's data.

You get an answer in the report, and later the number of the version with the fix. Please keep the
details private until that version is out. If you want, the release notes name you. There is no paid
bounty: Lyra is made in spare time.

## Which versions get fixes

Only the newest version of [Lyra for Windows](https://github.com/AfterColour/lyra-browser/releases/latest)
and of [Lyra for Android](https://github.com/AfterColour/lyra-browser-android/releases/latest). Fixes come as
a new version, and Lyra updates itself.

## What to report

- A page that runs code outside its sandbox, reads files of the computer or phone, or reads data of another site.
- Ways to get at saved passwords, passkeys, sync data or VPN keys.
- A false address: the address field shows one site while the page belongs to another.
- Pages or requests that go around the VPN while it is on.
- Weak points of the updater, the installer or the installation of extensions.

Problems of the WebKit engine that Lyra did not change also concern Safari and other browsers.
Send those to the [WebKit security team](https://webkit.org/security-policy/) as well.

---

## Как сообщить об уязвимости

Пожалуйста, не открывайте публичное обращение. Воспользуйтесь
[закрытой формой](https://github.com/AfterColour/lyra-browser/security/advisories/new): сообщение увидите
только вы и те, кто ведёт проект. Форма общая для Lyra для Windows и для Android, нужен аккаунт GitHub.

Что поможет:

- версия Lyra (Windows: «Настройки» → «О программе»; Android: «Настройки» → «О приложении») и версия системы;
- что может сделать злоумышленник и что для этого должен сделать пользователь (открыть страницу, нажать что-то, ничего);
- шаги или небольшая страница, на которой видна проблема;
- есть ли она в других браузерах, прежде всего в Safari: у Lyra с ним общий движок.

Не присылайте настоящие пароли, ключи и чужие данные.

Ответ придёт в этом же сообщении, а позже там появится номер версии с исправлением. До её выхода,
пожалуйста, не публикуйте подробности. Если хотите, мы назовём вас в описании выпуска. Денежных
вознаграждений нет: Lyra делают в свободное время.

## Какие версии получают исправления

Только последняя версия [Lyra для Windows](https://github.com/AfterColour/lyra-browser/releases/latest)
и последняя [Lyra для Android](https://github.com/AfterColour/lyra-browser-android/releases/latest). Исправления
выходят новой версией, Lyra обновляется сама.

## О чём сообщать

- Страница выполняет код вне песочницы, читает файлы компьютера или телефона либо данные другого сайта.
- Можно добраться до сохранённых паролей, ключей доступа, данных синхронизации или ключей VPN.
- Адресная строка показывает один сайт, а страница принадлежит другому.
- При включённом VPN страницы или запросы идут в обход него.
- Слабые места обновления, установщика или установки расширений.

Проблемы движка WebKit, которые Lyra не вносила, касаются и Safari с другими браузерами. Отправьте их
ещё и [команде безопасности WebKit](https://webkit.org/security-policy/).
