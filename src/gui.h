#ifndef GUI_H
#define GUI_H

#include <windows.h>

#define GUI_COLOR_PANEL   RGB(255, 255, 255)
#define GUI_COLOR_LOG     RGB(28, 30, 34)
#define GUI_COLOR_TEXT    RGB(28, 30, 34)

#define GUI_CTL_H 30

void  GuiInit(void);
int   GuiScale(int v);
HFONT GuiFont(void);
HFONT GuiBoldFont(void);
HBRUSH GuiPanelBrush(void);
HBRUSH GuiLogBrush(void);

HWND GuiLabel (HWND parent, int id, const WCHAR* text, int x, int y, int w, int h);
HWND GuiGroup (HWND parent, int id, const WCHAR* text, int x, int y, int w, int h);
HWND GuiButton(HWND parent, int id, const WCHAR* text, int x, int y, int w, int h);
HWND GuiButtonPrimary(HWND parent, int id, const WCHAR* text, int x, int y, int w, int h);
HWND GuiCheck (HWND parent, int id, const WCHAR* text, int x, int y, int w, int h);
HWND GuiEdit  (HWND parent, int id, int x, int y, int w, int h, DWORD extraStyles);
HWND GuiCombo (HWND parent, int id, int x, int y, int w, int h);
HWND GuiList  (HWND parent, int id, int x, int y, int w, int h);
HWND GuiLog   (HWND parent, int id, int x, int y, int w, int h);

void GuiComboMeasure(HWND ctl, MEASUREITEMSTRUCT* mi);
void GuiComboDraw   (HWND ctl, DRAWITEMSTRUCT* di);
void GuiListMeasure(HWND ctl, MEASUREITEMSTRUCT* mi);

#endif
