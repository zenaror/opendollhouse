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

struct CompactSupplementalText {
    const char *edit,*description,*pageTooLong;
    const char* emptyInventory[3];
    const char* view;
};
inline const CompactSupplementalText& CompactSupplementalControls() {
    static constexpr CompactSupplementalText labels[]{
        {"Edit", "Description", "Page exceeds its text limit", {"No gifts.", "No magic items.", "Nothing else."}, "View"},
        {"Edit", "Description", "Page exceeds its text limit", {"No gifts.", "No magic items.", "Nothing else."}, "View"},
        {"Modifier", "Description", "Texte trop long pour cette page", {"Aucun cadeau.", "Aucun objet magique.", "Aucun autre objet."}, "Vue"},
        {"Bearbeiten", "Beschreibung", "Zu viel Text für diese Seite", {"Keine Geschenke.", "Keine magischen Objekte.", "Keine weiteren Objekte."}, "Ansicht"},
        {"Modifica", "Descrizione", "Testo troppo lungo per la pagina", {"Nessun regalo.", "Nessun oggetto magico.", "Nessun altro oggetto."}, "Vista"},
        {"Editar", "Descripción", "El texto supera el límite de la página", {"No hay regalos.", "No hay objetos mágicos.", "No hay más objetos."}, "Vista"},
        {"Bewerken", "Beschrijving", "Tekst past niet op deze pagina", {"Geen cadeaus.", "Geen magische voorwerpen.", "Geen andere voorwerpen."}, "Weergave"},
        {"Rediger", "Beskrivelse", "Teksten er for lang til siden", {"Ingen gaver.", "Ingen magiske genstande.", "Ingen andre genstande."}, "Visning"},
        {"Redigera", "Beskrivning", "Texten är för lång för sidan", {"Inga presenter.", "Inga magiska föremål.", "Inga andra föremål."}, "Vy"},
        {"Rediger", "Beskrivelse", "Teksten er for lang for siden", {"Ingen gaver.", "Ingen magiske gjenstander.", "Ingen andre gjenstander."}, "Visning"},
        {"Muokkaa", "Kuvaus", "Teksti on liian pitkä sivulle", {"Ei lahjoja.", "Ei taikaesineitä.", "Ei muita esineitä."}, "Näkymä"},
        {"עריכה", "תיאור", "הטקסט ארוך מדי לעמוד", {"אין מתנות.", "אין פריטי קסם.", "אין פריטים נוספים."}, "תצוגה"},
        {"Правка", "Описание", "Текст не помещается на странице", {"Нет подарков.", "Нет волшебных предметов.", "Нет других предметов."}, "Вид"},
        {"Editar", "Descrição", "Texto excede o limite da página", {"Sem presentes.", "Sem itens mágicos.", "Sem outros itens."}, "Vista"},
        {"編集", "説明", "このページの文字数制限を超えています", {"贈り物がありません。", "魔法のアイテムがありません。", "ほかのアイテムがありません。"}, "表示"},
        {"Edytuj", "Opis", "Tekst jest za długi na tę stronę", {"Brak prezentów.", "Brak magicznych przedmiotów.", "Brak innych przedmiotów."}, "Widok"},
        {"编辑", "说明", "文本超过本页限制", {"没有礼物。", "没有魔法物品。", "没有其他物品。"}, "视图"},
        {"編輯", "說明", "文字超過本頁限制", {"沒有禮物。", "沒有魔法物品。", "沒有其他物品。"}, "檢視"},
        {"แก้ไข", "คำอธิบาย", "ข้อความยาวเกินขีดจำกัดของหน้า", {"ไม่มีของขวัญ", "ไม่มีไอเท็มเวทมนตร์", "ไม่มีสิ่งของอื่น"}, "มุมมอง"},
        {"편집", "설명", "페이지의 글자 수 제한을 초과했습니다", {"선물이 없습니다.", "마법 아이템이 없습니다.", "다른 아이템이 없습니다."}, "보기"},
    };
    const auto language=original::TextLanguage();
    return labels[language>=1 && language<=20 ? language-1 : 0];
}
}
