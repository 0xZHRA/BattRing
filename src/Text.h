// Everything BattRing says, in every language it speaks.
// To add a language: add a column here, its name to kLanguages, its code to detect(), a choice to Flyout::optionsPage(),
// and raise the limit in loadSettings().
#pragma once
#include <windows.h>
#include <iterator>
#include <string>

namespace text {

enum Language { Automatic, English, Arabic, Spanish, French };
inline constexpr PCWSTR kLanguages[] = {nullptr, L"English", L"العربية", L"Español", L"Français"};

enum Id {
    Looking, Exit, Left, Right, Case, Low, Medium, Full, Empty, NoBatteries, NoReading, NotLive, Charging, LowTitle,
    // the panel
    Show, Hide, Details, WithoutReading,
    // where the batteries appear
    Places, OneStaysOn, OnTaskbar, OnTaskbarHow, QuickSettings, QuickSettingsHow, QuickSettingsHelp, Side, SideLeft, SideRight,
    // its options
    Options, Back, RingColour, Green, Blue, Purple, Orange, Plain, RingSize, Small, Normal, Large, ShowPercent, LowAlert, Off, EveryScreen,
    LanguageLabel, FollowWindows, StartWithWindows, MoreReceivers, CheckUpdates, Checking, UpToDate, UpdateReady, UpdatePrivate, UpdateFailed,
    OpenLog, Version,
    // one device
    RenameHelp, MoveFirst,
    Count
};

inline constexpr PCWSTR kTable[][4] = {
    {L"Looking for devices…", L"جارٍ البحث عن الأجهزة…", L"Buscando dispositivos…", L"Recherche d’appareils…"},
    {L"Exit", L"خروج", L"Salir", L"Quitter"},
    {L"Left", L"اليسرى", L"Izquierdo", L"Gauche"},
    {L"Right", L"اليمنى", L"Derecho", L"Droit"},
    {L"Case", L"العلبة", L"Estuche", L"Boîtier"},
    {L"Low", L"منخفض", L"Baja", L"Bas"},
    {L"Med", L"متوسط", L"Media", L"Moyen"},
    {L"Full", L"ممتلئ", L"Llena", L"Plein"},
    {L"Empty", L"فارغ", L"Vacía", L"Vide"},
    {L"No batteries to show", L"لا توجد بطاريات لعرضها", L"No hay baterías que mostrar", L"Aucune batterie à afficher"},
    {L"no reading", L"لا توجد قراءة", L"sin lectura", L"pas de mesure"},
    {L"not live", L"قراءة سابقة", L"lectura anterior", L"mesure ancienne"},
    {L"charging", L"قيد الشحن", L"cargando", L"en charge"},
    {L"Low battery", L"البطارية منخفضة", L"Batería baja", L"Batterie faible"},

    {L"Show", L"إظهار", L"Mostrar", L"Afficher"},
    {L"Hide", L"إخفاء", L"Ocultar", L"Masquer"},
    {L"rename", L"إعادة التسمية", L"cambiar nombre", L"renommer"},
    {L"No reading: ", L"بلا قراءة: ", L"Sin lectura: ", L"Sans mesure : "},
    {L"Show batteries in", L"عرض البطاريات في", L"Mostrar las baterías en", L"Afficher les batteries dans"},
    {L"One of them has to stay on", L"يجب أن يبقى أحدهما مفعّلًا", L"Uno de los dos debe quedar activo", L"L’un des deux doit rester actif"},
    {L"Taskbar", L"شريط المهام", L"Barra de tareas", L"Barre des tâches"},
    {L"Always visible", L"ظاهرة دائمًا", L"Siempre visible", L"Toujours visible"},
    {L"Quick Settings", L"الإعدادات السريعة", L"Config. rápida", L"Réglages rapides"},
    {L"Click the sound icon", L"انقر أيقونة الصوت", L"En el icono de sonido", L"Via l’icône du son"},
    {L"Click the sound icon near the clock to see them.", L"انقر أيقونة الصوت بجوار الساعة لرؤيتها.", L"Pulsa el icono de sonido junto al reloj.", L"Cliquez sur l’icône du son, près de l’horloge."},
    {L"Side", L"الجهة", L"Lado", L"Côté"},
    {L"Left", L"اليسار", L"Izquierda", L"Gauche"},
    {L"Right", L"اليمين", L"Derecha", L"Droite"},

    {L"Options", L"الخيارات", L"Opciones", L"Options"},
    {L"Back", L"رجوع", L"Atrás", L"Retour"},
    {L"Colour", L"اللون", L"Color", L"Couleur"},
    {L"Green", L"أخضر", L"Verde", L"Vert"},
    {L"Blue", L"أزرق", L"Azul", L"Bleu"},
    {L"Purple", L"بنفسجي", L"Morado", L"Violet"},
    {L"Orange", L"برتقالي", L"Naranja", L"Orange"},
    {L"Black and white", L"أبيض وأسود", L"Blanco y negro", L"Noir et blanc"},
    {L"Size", L"الحجم", L"Tamaño", L"Taille"},
    {L"Small", L"صغير", L"Pequeño", L"Petite"},
    {L"Normal", L"عادي", L"Normal", L"Normale"},
    {L"Large", L"كبير", L"Grande", L"Grande"},
    {L"Percentages", L"النسب المئوية", L"Porcentajes", L"Pourcentages"},
    {L"Low alert", L"تنبيه الانخفاض", L"Aviso de baja", L"Alerte faible"},
    {L"Off", L"لا", L"No", L"Non"},
    {L"Every screen", L"كل الشاشات", L"Todas las pantallas", L"Tous les écrans"},
    {L"Language", L"اللغة", L"Idioma", L"Langue"},
    {L"Same as Windows", L"مثل ويندوز", L"Igual que Windows", L"Comme Windows"},
    {L"Start with Windows", L"التشغيل مع ويندوز", L"Iniciar con Windows", L"Démarrer avec Windows"},
    {L"Logitech, Razer, SteelSeries (beta)", L"Logitech وRazer وSteelSeries (تجريبي)", L"Logitech, Razer, SteelSeries (beta)", L"Logitech, Razer, SteelSeries (bêta)"},
    {L"Check for updates", L"البحث عن التحديثات", L"Buscar actualizaciones", L"Rechercher des mises à jour"},
    {L"Checking…", L"جارٍ التحقق…", L"Buscando…", L"Vérification…"},
    {L"You have the latest version.", L"لديك أحدث إصدار.", L"Tienes la última versión.", L"Vous avez la dernière version."},
    {L"New version: ", L"إصدار جديد: ", L"Versión nueva: ", L"Nouvelle version : "},
    {L"Downloads aren’t public yet.", L"التنزيلات ليست عامة بعد.", L"Las descargas aún no son públicas.", L"Téléchargements pas encore publics."},
    {L"Couldn’t reach GitHub.", L"تعذر الوصول إلى GitHub.", L"No se pudo conectar con GitHub.", L"GitHub est injoignable."},
    {L"Log", L"الملف", L"Registro", L"Journal"},
    {L"Version ", L"الإصدار ", L"Versión ", L"Version "},

    {L"Type any name you like.", L"اكتب أي اسم تريده.", L"Escribe el nombre que quieras.", L"Tapez le nom de votre choix."},
    {L"Show first", L"عرضه أولًا", L"Mostrar primero", L"Afficher en premier"},
};
static_assert(std::size(kTable) == Count);

inline Language detect() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_ARABIC: return Arabic;
        case LANG_SPANISH: return Spanish;
        case LANG_FRENCH: return French;
        default: return English;
    }
}

inline int column = 0; // set by use(), one per process

inline void use(DWORD setting) {
    column = (setting == Automatic || setting >= std::size(kLanguages) ? detect() : int(setting)) - 1;
}
inline bool rightToLeft() { return column == Arabic - 1; }
inline PCWSTR get(Id id) { return kTable[id][column]; }

// The words that come from the reader.
inline std::wstring level(const std::wstring& s) {
    return s == L"Low" ? get(Low) : s == L"Med" ? get(Medium) : s == L"Full" ? get(Full) : s == L"Empty" ? get(Empty) : s;
}
inline std::wstring part(const std::wstring& s) {
    return s == L"Left" ? get(Left) : s == L"Right" ? get(Right) : s == L"Case" ? get(Case) : s;
}

} // namespace text
