# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
# -*- coding: utf-8 -*-
"""Arabic and French translations for the translation system, toolbar
customization, Most Visited upgrade, expanded backgrounds and UX additions.

Keyed by translation context; the second level maps the English source
string to its translation. %1/%2 placeholders must be preserved verbatim.
Merged into the base catalogs by fill_translations.py.
"""

AR_NEW = {
    "BackgroundStore": {
        "This image is too large to use as a background.":
            "هذه الصورة أكبر من أن تُستخدم كخلفية.",
    },
    "BrowserWindow": {
        "Translate": "ترجمة",
        "Show original": "إظهار النص الأصلي",
        "Reopen closed tab": "إعادة فتح تبويب مغلق",
        "This page cannot be translated": "لا يمكن ترجمة هذه الصفحة",
        "Set up a translation service first…": "قم بإعداد خدمة ترجمة أولاً…",
        "Translate page to %1": "ترجمة الصفحة إلى %1",
        "Translate page to…": "ترجمة الصفحة إلى…",
        "Translate selection…": "ترجمة التحديد…",
        "Translation settings…": "إعدادات الترجمة…",
        "Translate page…": "ترجمة الصفحة…",
        "Focus the address bar": "التركيز على شريط العنوان",
        "Find in page": "البحث في الصفحة",
        "Downloads": "التنزيلات",
        "Browsing history": "سجل التصفح",
        "Settings": "الإعدادات",
        "Zoom in / out / reset": "تكبير / تصغير / إعادة تعيين",
        "Zoom in / out": "تكبير / تصغير",
        "Switch to tab 1–8": "التبديل إلى التبويب 1–8",
        "Switch to the last tab": "التبديل إلى آخر تبويب",
        "Stop loading / close overlay": "إيقاف التحميل / إغلاق العنصر العائم",
        "Keyboard shortcuts": "اختصارات لوحة المفاتيح",
        "Keyboard shortcuts…": "اختصارات لوحة المفاتيح…",
        "Translate selection": "ترجمة التحديد",
        "No translation service is configured.\nSet one up in Settings > Translation.":
            "لم يتم تكوين خدمة ترجمة.\nقم بإعدادها في الإعدادات > الترجمة.",
    },
    "NewTabPage": {
        "Add shortcut": "إضافة اختصار",
        "All": "الكل",
        "Dark": "داكن",
        "Nature": "طبيعة",
        "Abstract": "تجريدي",
        "Gradients": "تدرجات",
        "Purple": "بنفسجي",
        "My images": "صوري",
        "Image fit": "ملاءمة الصورة",
        "Fill": "تعبئة",
        "Fit": "احتواء",
        "Tile": "تبليط",
        "Position": "الموضع",
        "Center": "وسط",
        "Top": "أعلى",
        "Bottom": "أسفل",
        "Shuffle on every new tab": "خلفية عشوائية مع كل تبويب جديد",
        "Obsidian": "أوبسيديان",
        "Carbon Weave": "نسيج الكربون",
        "Midnight Fjord": "مضيق منتصف الليل",
        "Tundra Mist": "ضباب التندرا",
        "Pine Hollow": "وادي الصنوبر",
        "Orbital": "مداري",
        "Facets": "أوجه",
        "Evening Fade": "تلاشي المساء",
        "Morning Light": "ضوء الصباح",
        "Violet Tide": "مدّ بنفسجي",
        "Amethyst": "جمشت",
        "Lilac Haze": "سديم الليلك",
    },
    "PageTranslator": {
        "This page cannot be translated.": "لا يمكن ترجمة هذه الصفحة.",
        "Could not read the page text.": "تعذّر قراءة نص الصفحة.",
        "No translatable text found on this page.":
            "لا يوجد نص قابل للترجمة في هذه الصفحة.",
        "No translation service is configured. Set one in Settings > Translation.":
            "لم يتم تكوين خدمة ترجمة. قم بإعدادها في الإعدادات > الترجمة.",
        "Translation service unavailable.": "خدمة الترجمة غير متاحة.",
    },
    "SelectionTranslationPopup": {
        "Translate selection": "ترجمة التحديد",
        "Close": "إغلاق",
        "Copy": "نسخ",
        "Copied": "تم النسخ",
        "Translating…": "جارٍ الترجمة…",
    },
    "SettingsDialog": {
        "Testing the service…": "جارٍ اختبار الخدمة…",
        "Connection failed: %1": "فشل الاتصال: %1",
        "The service responded but reported no languages.":
            "استجابت الخدمة لكنها لم تُبلغ عن أي لغات.",
        "Service reachable — %1 languages available.":
            "الخدمة متاحة — توجد %1 لغة.",
        "Toolbar": "شريط الأدوات",
        "Translation": "الترجمة",
        "No service configured — nothing is ever sent.":
            "لا توجد خدمة مكوّنة — لا يُرسل أي شيء إطلاقًا.",
        "Configured: %1": "المُكوَّن: %1",
        "This address is not allowed. Use https:// (or http://localhost:port for a local instance).":
            "هذا العنوان غير مسموح. استخدم https:// (أو http://localhost:port لخادم محلي).",
        "No translations recorded yet.": "لم تُسجَّل أي ترجمات بعد.",
        "%1 page translation(s) recorded (page address and languages only — never page text).":
            "تم تسجيل %1 من ترجمات الصفحات (عنوان الصفحة واللغات فقط — وليس نص الصفحة أبدًا).",
        "Layout and density": "التخطيط والكثافة",
        "Toolbar density": "كثافة شريط الأدوات",
        "Compact": "مضغوط",
        "Comfortable": "مريح",
        "Spacious": "واسع",
        "Icon size": "حجم الأيقونات",
        "Small (16 px)": "صغير (16 بكسل)",
        "Default (18 px)": "افتراضي (18 بكسل)",
        "Large (22 px)": "كبير (22 بكسل)",
        "Address bar placement": "موضع شريط العنوان",
        "Centered": "في الوسط",
        "Left-aligned": "محاذٍ لليسار",
        "Address bar shape": "شكل شريط العنوان",
        "Rounded": "بزوايا دائرية",
        "Pill": "كبسولة",
        "Toolbar buttons": "أزرار شريط الأدوات",
        "Tick the buttons to show and drag them (or use the arrows) to reorder. Back, forward and reload are always visible.":
            "حدّد الأزرار لإظهارها واسحبها (أو استخدم الأسهم) لإعادة ترتيبها. "
            "أزرار الرجوع والتقدم وإعادة التحميل ظاهرة دائمًا.",
        "Home": "الرئيسية",
        "Bookmark (star)": "علامة مرجعية (نجمة)",
        "Translate": "ترجمة",
        "Move up": "تحريك لأعلى",
        "Move down": "تحريك لأسفل",
        "Number of shortcuts": "عدد الاختصارات",
        "Base shortcuts on browsing history (uncheck to show pinned shortcuts only — nothing is derived from history)":
            "بناء الاختصارات على سجل التصفح (ألغِ التحديد لإظهار الاختصارات المثبتة "
            "فقط — لا يُستخرج أي شيء من السجل)",
        "Translation service": "خدمة الترجمة",
        "Page translation uses a LibreTranslate-compatible service YOU configure — for example a self-hosted instance (http://localhost:5000) or any server you trust. NØR ships no translation cloud and performs no scraping.\nText you translate is sent to this service, and ONLY when you explicitly choose Translate. Nothing is sent otherwise, there are no accounts and no telemetry. Plain http is allowed only for localhost.":
            "تستخدم ترجمة الصفحات خدمة متوافقة مع LibreTranslate تقوم أنت بتكوينها — "
            "مثل خادم تستضيفه بنفسك (http://localhost:5000) أو أي خادم تثق به. "
            "لا يضمّن NØR أي سحابة ترجمة ولا يقوم بأي كشط.\n"
            "يُرسَل النص الذي تترجمه إلى هذه الخدمة، وذلك فقط عندما تختار «ترجمة» "
            "صراحةً. لا يُرسَل أي شيء بخلاف ذلك، ولا توجد حسابات ولا قياس عن بُعد. "
            "يُسمح بـ http العادي لـ localhost فقط.",
        "Service address": "عنوان الخدمة",
        "API key (optional, stored only on this device)":
            "مفتاح API (اختياري، يُخزَّن على هذا الجهاز فقط)",
        "Test": "اختبار",
        "Translation preferences": "تفضيلات الترجمة",
        "Target language": "اللغة الهدف",
        "Follow the interface language": "اتباع لغة الواجهة",
        "Offer to translate pages that appear to be in another language (still requires your click)":
            "اقتراح ترجمة الصفحات التي تبدو بلغة أخرى (يستلزم نقرك أيضًا)",
        "Translation history": "سجل الترجمة",
        "Keep a history of page translations (address and languages only)":
            "الاحتفاظ بسجل ترجمات الصفحات (العنوان واللغات فقط)",
        "Clear history": "مسح السجل",
        "Arabic switches the whole interface to right-to-left. Full-page and selection translation live in the Translation section.":
            "العربية تحوّل الواجهة بأكملها إلى اليمين واليسار. ترجمة الصفحة الكاملة "
            "والتحديد موجودة في قسم الترجمة.",
    },
    "TabWidget": {
        "Unmute tab": "إلغاء كتم التبويب",
        "Mute tab": "كتم التبويب",
        "Close tab (Ctrl+W)": "إغلاق التبويب (Ctrl+W)",
    },
    "TranslationBar": {
        "Close": "إغلاق",
        "Translate": "ترجمة",
        "Show original": "إظهار النص الأصلي",
        "Retry": "إعادة المحاولة",
        "Settings…": "الإعدادات…",
        "This page appears to be in %1.": "يبدو أن هذه الصفحة باللغة %1.",
        "another language": "لغة أخرى",
        "Translating to %1… %2%": "جارٍ الترجمة إلى %1… %2%",
        "Translating to %1…": "جارٍ الترجمة إلى %1…",
        "Translated to %1.": "تمت الترجمة إلى %1.",
    },
    "WebView": {
        "Show original": "إظهار النص الأصلي",
        "Translate page to %1": "ترجمة الصفحة إلى %1",
        "Translate selection": "ترجمة التحديد",
    },
}

FR_NEW = {
    "BackgroundStore": {
        "This image is too large to use as a background.":
            "Cette image est trop grande pour servir d'arrière-plan.",
    },
    "BrowserWindow": {
        "Translate": "Traduire",
        "Show original": "Afficher l'original",
        "Reopen closed tab": "Rouvrir l'onglet fermé",
        "This page cannot be translated": "Cette page ne peut pas être traduite",
        "Set up a translation service first…":
            "Configurez d'abord un service de traduction…",
        "Translate page to %1": "Traduire la page en %1",
        "Translate page to…": "Traduire la page en…",
        "Translate selection…": "Traduire la sélection…",
        "Translation settings…": "Paramètres de traduction…",
        "Translate page…": "Traduire la page…",
        "Focus the address bar": "Activer la barre d'adresse",
        "Find in page": "Rechercher dans la page",
        "Downloads": "Téléchargements",
        "Browsing history": "Historique de navigation",
        "Settings": "Paramètres",
        "Zoom in / out / reset": "Zoom avant / arrière / réinitialiser",
        "Zoom in / out": "Zoom avant / arrière",
        "Switch to tab 1–8": "Passer à l'onglet 1–8",
        "Switch to the last tab": "Passer au dernier onglet",
        "Stop loading / close overlay": "Arrêter le chargement / fermer le volet",
        "Keyboard shortcuts": "Raccourcis clavier",
        "Keyboard shortcuts…": "Raccourcis clavier…",
        "Translate selection": "Traduire la sélection",
        "No translation service is configured.\nSet one up in Settings > Translation.":
            "Aucun service de traduction n'est configuré.\n"
            "Configurez-en un dans Paramètres > Traduction.",
    },
    "NewTabPage": {
        "Add shortcut": "Ajouter un raccourci",
        "All": "Tous",
        "Dark": "Sombre",
        "Nature": "Nature",
        "Abstract": "Abstrait",
        "Gradients": "Dégradés",
        "Purple": "Violet",
        "My images": "Mes images",
        "Image fit": "Ajustement de l'image",
        "Fill": "Remplir",
        "Fit": "Ajuster",
        "Tile": "Mosaïque",
        "Position": "Position",
        "Center": "Centre",
        "Top": "Haut",
        "Bottom": "Bas",
        "Shuffle on every new tab": "Aléatoire à chaque nouvel onglet",
        "Obsidian": "Obsidienne",
        "Carbon Weave": "Tissage carbone",
        "Midnight Fjord": "Fjord de minuit",
        "Tundra Mist": "Brume de toundra",
        "Pine Hollow": "Vallée de pins",
        "Orbital": "Orbital",
        "Facets": "Facettes",
        "Evening Fade": "Fondu du soir",
        "Morning Light": "Lumière du matin",
        "Violet Tide": "Marée violette",
        "Amethyst": "Améthyste",
        "Lilac Haze": "Brume lilas",
    },
    "PageTranslator": {
        "This page cannot be translated.": "Cette page ne peut pas être traduite.",
        "Could not read the page text.": "Impossible de lire le texte de la page.",
        "No translatable text found on this page.":
            "Aucun texte traduisible trouvé sur cette page.",
        "No translation service is configured. Set one in Settings > Translation.":
            "Aucun service de traduction n'est configuré. "
            "Configurez-en un dans Paramètres > Traduction.",
        "Translation service unavailable.": "Service de traduction indisponible.",
    },
    "SelectionTranslationPopup": {
        "Translate selection": "Traduire la sélection",
        "Close": "Fermer",
        "Copy": "Copier",
        "Copied": "Copié",
        "Translating…": "Traduction…",
    },
    "SettingsDialog": {
        "Testing the service…": "Test du service…",
        "Connection failed: %1": "Échec de connexion : %1",
        "The service responded but reported no languages.":
            "Le service a répondu mais n'a signalé aucune langue.",
        "Service reachable — %1 languages available.":
            "Service accessible — %1 langues disponibles.",
        "Toolbar": "Barre d'outils",
        "Translation": "Traduction",
        "No service configured — nothing is ever sent.":
            "Aucun service configuré — rien n'est jamais envoyé.",
        "Configured: %1": "Configuré : %1",
        "This address is not allowed. Use https:// (or http://localhost:port for a local instance).":
            "Cette adresse n'est pas autorisée. Utilisez https:// "
            "(ou http://localhost:port pour une instance locale).",
        "No translations recorded yet.":
            "Aucune traduction enregistrée pour le moment.",
        "%1 page translation(s) recorded (page address and languages only — never page text).":
            "%1 traduction(s) de page enregistrées (adresse de la page et langues "
            "uniquement — jamais le texte de la page).",
        "Layout and density": "Disposition et densité",
        "Toolbar density": "Densité de la barre d'outils",
        "Compact": "Compacte",
        "Comfortable": "Confortable",
        "Spacious": "Spacieuse",
        "Icon size": "Taille des icônes",
        "Small (16 px)": "Petites (16 px)",
        "Default (18 px)": "Par défaut (18 px)",
        "Large (22 px)": "Grandes (22 px)",
        "Address bar placement": "Position de la barre d'adresse",
        "Centered": "Centrée",
        "Left-aligned": "Alignée à gauche",
        "Address bar shape": "Forme de la barre d'adresse",
        "Rounded": "Arrondie",
        "Pill": "Pilule",
        "Toolbar buttons": "Boutons de la barre d'outils",
        "Tick the buttons to show and drag them (or use the arrows) to reorder. Back, forward and reload are always visible.":
            "Cochez les boutons à afficher et faites-les glisser (ou utilisez les "
            "flèches) pour les réordonner. Précédent, suivant et recharger sont "
            "toujours visibles.",
        "Home": "Accueil",
        "Bookmark (star)": "Favori (étoile)",
        "Translate": "Traduire",
        "Move up": "Monter",
        "Move down": "Descendre",
        "Number of shortcuts": "Nombre de raccourcis",
        "Base shortcuts on browsing history (uncheck to show pinned shortcuts only — nothing is derived from history)":
            "Fonder les raccourcis sur l'historique de navigation (décochez pour "
            "n'afficher que les raccourcis épinglés — rien n'est dérivé de "
            "l'historique)",
        "Translation service": "Service de traduction",
        "Page translation uses a LibreTranslate-compatible service YOU configure — for example a self-hosted instance (http://localhost:5000) or any server you trust. NØR ships no translation cloud and performs no scraping.\nText you translate is sent to this service, and ONLY when you explicitly choose Translate. Nothing is sent otherwise, there are no accounts and no telemetry. Plain http is allowed only for localhost.":
            "La traduction de pages utilise un service compatible LibreTranslate "
            "que VOUS configurez — par exemple une instance auto-hébergée "
            "(http://localhost:5000) ou tout serveur auquel vous faites confiance. "
            "NØR n'embarque aucun cloud de traduction et ne pratique aucun "
            "scraping.\n"
            "Le texte que vous traduisez est envoyé à ce service, et UNIQUEMENT "
            "lorsque vous choisissez explicitement Traduire. Rien n'est envoyé "
            "sinon : pas de compte, pas de télémétrie. Le HTTP simple n'est "
            "autorisé que pour localhost.",
        "Service address": "Adresse du service",
        "API key (optional, stored only on this device)":
            "Clé API (facultative, stockée uniquement sur cet appareil)",
        "Test": "Tester",
        "Translation preferences": "Préférences de traduction",
        "Target language": "Langue cible",
        "Follow the interface language": "Suivre la langue de l'interface",
        "Offer to translate pages that appear to be in another language (still requires your click)":
            "Proposer de traduire les pages qui semblent être dans une autre "
            "langue (un clic de votre part reste requis)",
        "Translation history": "Historique de traduction",
        "Keep a history of page translations (address and languages only)":
            "Conserver un historique des traductions de pages "
            "(adresse et langues uniquement)",
        "Clear history": "Effacer l'historique",
        "Arabic switches the whole interface to right-to-left. Full-page and selection translation live in the Translation section.":
            "L'arabe fait passer toute l'interface de droite à gauche. La "
            "traduction de page et de sélection se trouve dans la section "
            "Traduction.",
    },
    "TabWidget": {
        "Unmute tab": "Réactiver le son de l'onglet",
        "Mute tab": "Couper le son de l'onglet",
        "Close tab (Ctrl+W)": "Fermer l'onglet (Ctrl+W)",
    },
    "TranslationBar": {
        "Close": "Fermer",
        "Translate": "Traduire",
        "Show original": "Afficher l'original",
        "Retry": "Réessayer",
        "Settings…": "Paramètres…",
        "This page appears to be in %1.": "Cette page semble être en %1.",
        "another language": "une autre langue",
        "Translating to %1… %2%": "Traduction en %1… %2 %",
        "Translating to %1…": "Traduction en %1…",
        "Translated to %1.": "Traduite en %1.",
    },
    "WebView": {
        "Show original": "Afficher l'original",
        "Translate page to %1": "Traduire la page en %1",
        "Translate selection": "Traduire la sélection",
    },
}
