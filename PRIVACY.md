# Privacy · Конфиденциальность

Lyra has no accounts, no telemetry and no ads. The project runs no servers of its own and
collects nothing about you. Your history, bookmarks, passwords, settings and site data stay on
your computer, in `%LOCALAPPDATA%\Lyra`, unless you turn on sync (see the table).

Sites you open see what any browser sends them. Apart from that, Lyra itself contacts these
services:

| What | Service | What it receives |
|---|---|---|
| Update check, once a day | GitHub Pages (`aftercolour.github.io`), then GitHub Releases for the download | a normal web request, as when you open the page |
| Ad and tracker filter lists, when the ad blocker is on | `easylist.to`, `easylist-downloads.adblockplus.org` | a request for the list file |
| Phishing site list, twice a day, when deceptive-site warnings are on | `phish.co.za` (the Phishing.Database project) | a request for the list file; the addresses you open are checked on your computer and never sent |
| Lists of revoked certificates, when the check is on | the organizations that issue sites' certificates (for example Let's Encrypt, DigiCert), at the address named in the certificate | a request for the list file; some issuers keep many small lists, so the file narrows down the certificate but does not name the site |
| Weather on the start page, when the widget is on | Open-Meteo (`open-meteo.com`) | the coordinates of the city you chose, or the name you type when searching for a city |
| Picture of the day on the start page, when you choose it | Microsoft Bing (`bing.com`) | a request for the day's picture in your language |
| Page translation, only when you ask for it | Google Translate, or DeepL with your own API key | the text of the page being translated |
| Sync of bookmarks and open tabs, and of history, settings and passwords if you add them, only when you turn it on | the storage you choose: your own server over WebDAV (the address you enter), a folder on the computer that the program of your cloud keeps in sync, or, where Lyra offers it, a hidden folder of its own in your Google Drive (`googleapis.com`) | encrypted files; the key stays on your devices, so the storage sees their sizes and times but not what is in them. A server also gets the login and app password you entered |
| Installing or updating an extension | Chrome Web Store (`google.com`), Firefox Add-ons (`mozilla.org`) | a request for that extension |
| Installing a theme from the Vivaldi theme gallery | `themes.vivaldi.net` | a request for that theme |

What you type in the address bar goes to the search engine you chose in Settings, as in any
browser. Site icons are loaded from the sites themselves. Extensions you install, such as a
password manager, work with their own services under their own privacy policies.

**VPN.** Lyra has no VPN servers of its own: you add a WireGuard file of the VPN service you chose,
and that service then sees which sites you connect to, as your internet provider does without it. The
file with its key is kept encrypted on your computer. While the VPN is on, pages and everything in the
table above go through it; only addresses of your own computer and home network are opened directly.
Windows itself and other programs do not use it.

**Sites with protected video.** Lyra's engine has no DRM. When a site such as Netflix needs it, Lyra
offers to open that site in Microsoft Edge WebView2, a part of Windows, and does so only if you agree.
Microsoft's engine then loads the site: Lyra's ad blocker, tracking protection, VPN and location
override do not work there, and the DRM modules may contact Microsoft and Google for licenses and
updates, as they do in Edge. Its cookies are kept apart, in the `Edge` folder beside Lyra's data, and can
be deleted from the "Edge engine" badge in the address bar or with the rest of the browsing data. Lyra
turns off the engine's check of addresses at Microsoft (SmartScreen) and the sending of its crash reports.

**Crashes and problem reports.** Crash dumps are saved only on your computer. "Report a problem"
saves a text file on your computer and opens a new GitHub issue; nothing is sent unless you attach
the file yourself. The file lists Lyra's version, Windows, the graphics card, your settings,
extensions, recent crashes and Lyra's log, which names the sites that were open: look through it
before you share it.

Questions: [Issues](https://github.com/AfterColour/lyra-browser/issues).

---

В Lyra нет аккаунтов, телеметрии и рекламы. У проекта нет своих серверов, и он ничего о вас не
собирает. История, закладки, пароли, настройки и данные сайтов хранятся на вашем компьютере,
в `%LOCALAPPDATA%\Lyra`, если вы не включили синхронизацию (она описана в таблице).

Открытые сайты видят то же, что им передаёт любой браузер. Кроме этого, Lyra сама обращается
к таким сервисам:

| Что | Сервис | Что он получает |
|---|---|---|
| Проверка обновлений, раз в день | GitHub Pages (`aftercolour.github.io`), для загрузки — GitHub Releases | обычный веб-запрос, как при открытии страницы |
| Списки фильтров рекламы и трекеров, когда включён блокировщик | `easylist.to`, `easylist-downloads.adblockplus.org` | запрос файла списка |
| Список фишинговых сайтов, дважды в день, когда включены предупреждения о мошеннических сайтах | `phish.co.za` (проект Phishing.Database) | запрос файла списка; открываемые адреса проверяются на вашем компьютере и никуда не отправляются |
| Списки отозванных сертификатов, когда проверка включена | организации, выдающие сертификаты сайтам (например, Let's Encrypt, DigiCert), по адресу из самого сертификата | запрос файла списка; некоторые делят список на много мелких, тогда файл сужает круг сертификатов, но сайт не называет |
| Погода на стартовой странице, когда виджет включён | Open-Meteo (`open-meteo.com`) | координаты выбранного города или название, которое вы вводите при поиске города |
| Картинка дня на стартовой странице, если вы её выбрали | Microsoft Bing (`bing.com`) | запрос картинки дня на вашем языке |
| Перевод страницы, только по вашей команде | Google Переводчик или DeepL с вашим ключом API | текст переводимой страницы |
| Синхронизация закладок и открытых вкладок, а также истории, настроек и паролей, если вы их добавите; только если вы её включили | хранилище, которое вы выбрали: ваш сервер по WebDAV (адрес, который вы ввели), папка на компьютере, которую синхронизирует программа вашего облака, или, если Lyra его предлагает, скрытая папка Lyra на вашем Google Диске (`googleapis.com`) | зашифрованные файлы; ключ остаётся на ваших устройствах, поэтому хранилище видит их размер и время, но не содержимое. Сервер получает ещё логин и пароль приложения, которые вы ввели |
| Установка или обновление расширения | Chrome Web Store (`google.com`), Firefox Add-ons (`mozilla.org`) | запрос этого расширения |
| Установка темы из галереи тем Vivaldi | `themes.vivaldi.net` | запрос этой темы |

То, что вы вводите в адресную строку, уходит выбранной в настройках поисковой системе, как в любом
браузере. Значки сайтов загружаются с самих сайтов. Установленные вами расширения, например менеджер
паролей, работают со своими сервисами по собственным правилам конфиденциальности.

**VPN.** Своих VPN-серверов у Lyra нет: вы добавляете файл WireGuard того сервиса, который выбрали,
и он видит, к каким сайтам вы подключаетесь, как без VPN это видит ваш провайдер. Файл с ключом
хранится на вашем компьютере в зашифрованном виде. Пока VPN включён, через него идут и страницы, и
всё, что перечислено в таблице; напрямую открываются только адреса вашего компьютера и домашней сети.
Сама Windows и другие программы им не пользуются.

**Сайты с защищённым видео.** В движке Lyra нет DRM. Если он нужен сайту, например Netflix, Lyra
предлагает открыть этот сайт в Microsoft Edge WebView2, компоненте Windows, и делает это только с
вашего согласия. Тогда сайт загружает движок Microsoft: блокировщик рекламы, защита от слежки, VPN и
подмена локации Lyra там не действуют, а модули DRM могут обращаться к Microsoft и Google за лицензиями
и обновлениями, как и в самом Edge. Его cookie хранятся отдельно, в папке `Edge` рядом с данными Lyra;
удалить их можно через значок «Движок Edge» в адресной строке или вместе с остальными данными
просмотра. Проверку адресов в Microsoft (SmartScreen) и отправку отчётов о сбоях этого движка Lyra
отключает.

**Сбои и отчёты о проблемах.** Дампы сбоев сохраняются только на вашем компьютере. «Сообщить
о проблеме» сохраняет текстовый файл на вашем компьютере и открывает новое обращение на GitHub;
ничего не отправляется, пока вы сами не приложите файл. В файле есть версия Lyra, Windows,
видеокарта, ваши настройки, расширения, последние сбои и журнал Lyra с названиями открытых сайтов:
просмотрите его, прежде чем делиться.

Вопросы: [Issues](https://github.com/AfterColour/lyra-browser/issues).
