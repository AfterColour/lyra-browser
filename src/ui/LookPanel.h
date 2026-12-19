// Lyra — панель «Вид сайта»: цвета, шрифт, размер текста и свой CSS открытого сайта.
#pragma once

// Under the address field, on its right. Every change shows on the page at once (browser/SiteLook).
bool LookPanelAvailable();              // the open tab shows an http(s) page
bool LookPanelVisible();
void LookPanelToggle();
void LookPanelClose();
