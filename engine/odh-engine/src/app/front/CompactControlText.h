/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include "app/ui/OriginalTextEncoding.h"

namespace simapp::front {
// The touch controls have no equivalent caption in UIText.iff. Keep original
// resource strings for all commands that do have an entry.
struct CompactControlText {
    const char *room, *function, *fill, *invert, *select, *place, *sell, *destinations;
};
inline const CompactControlText& CompactControls() {
    static constexpr CompactControlText labels[] = {
        {"Room", "Function", "Fill", "Invert", "Select", "Place", "Sell", "Destinations"},
        {"Room", "Function", "Fill", "Invert", "Select", "Place", "Sell", "Destinations"},
        {"Pièce", "Fonction", "Remplir", "Inverser", "Sélectionner", "Placer", "Vendre", "Destinations"},
        {"Raum", "Funktion", "Füllen", "Umkehren", "Auswählen", "Platzieren", "Verkaufen", "Reiseziele"},
        {"Stanza", "Funzione", "Riempi", "Inverti", "Seleziona", "Colloca", "Vendi", "Destinazioni"},
        {"Habitación", "Función", "Rellenar", "Invertir", "Seleccionar", "Colocar", "Vender", "Destinos"},
        {"Kamer", "Functie", "Vullen", "Omkeren", "Selecteren", "Plaatsen", "Verkopen", "Bestemmingen"},
        {"Rum", "Funktion", "Fyld", "Vend", "Vælg", "Placér", "Sælg", "Destinationer"},
        {"Rum", "Funktion", "Fyll", "Omvänd", "Välj", "Placera", "Sälj", "Resmål"},
        {"Rom", "Funksjon", "Fyll", "Snu", "Velg", "Plasser", "Selg", "Reisemål"},
        {"Huone", "Toiminto", "Täytä", "Käännä", "Valitse", "Sijoita", "Myy", "Kohteet"},
        {"חדר", "שימוש", "מילוי", "היפוך", "בחירה", "הצבה", "מכירה", "יעדים"},
        {"Комната", "Назначение", "Залить", "Обратить", "Выбрать", "Разместить", "Продать", "Места"},
        {"Cômodo", "Função", "Preencher", "Inverter", "Selecionar", "Colocar", "Vender", "Destinos"},
        {"部屋", "用途", "塗りつぶし", "反転", "選択", "配置", "売却", "行き先"},
        {"Pokój", "Funkcja", "Wypełnij", "Odwróć", "Wybierz", "Umieść", "Sprzedaj", "Cele podróży"},
        {"房间", "功能", "填充", "反转", "选择", "放置", "出售", "目的地"},
        {"房間", "功能", "填滿", "反轉", "選擇", "放置", "出售", "目的地"},
        {"ห้อง", "หน้าที่", "เติม", "กลับด้าน", "เลือก", "วาง", "ขาย", "จุดหมาย"},
        {"방", "기능", "채우기", "반전", "선택", "배치", "판매", "목적지"},
    };
    const auto language = original::TextLanguage();
    return labels[language >= 1 && language <= 20 ? language - 1 : 0];
}
}
