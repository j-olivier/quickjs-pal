/*
 * QuickJS Intl.RelativeTimeFormat implementation
 */

#include <string.h>
#include <math.h>

#include "internal.h"
#include "util/cutils.h"
#include "intl_private.h"

static int isValidLocaleType(const char *str)
{
    int seg_len = 0;
    const char *p = str;
    while (*p) {
        if ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
            seg_len++;
            if (seg_len > 8)
                return 0;
            p++;
        } else if (*p == '-') {
            if (seg_len < 3 || seg_len > 8)
                return 0;
            seg_len = 0;
            p++;
        } else {
            return 0;
        }
    }
    if (seg_len < 3 || seg_len > 8)
        return 0;
    return 1;
}

static JSClassID jsRelativetimeformatClassId;

typedef struct {
    char *locale;
    char *localeCanonical;
    int numberingSystem;
    int has_numberingSystem_option;
    char *style;
    char *numeric;
} JSRelativeTimeFormatData;

static void jsRelativetimeformatFinalizer(JSRuntime *runtime, JSValue value)
{
    JSRelativeTimeFormatData *s = (JSRelativeTimeFormatData*)JS_GetOpaque(value, jsRelativetimeformatClassId);
    if (s) {
        runtime->Free(s->locale);
        runtime->Free(s->localeCanonical);
        runtime->Free(s->style);
        runtime->Free(s->numeric);
        runtime->Free(s);
    }
}

static JSClassDef jsRelativetimeformatClass = {
    "RelativeTimeFormat",
    .finalizer = jsRelativetimeformatFinalizer,
};

static JSValue jsRelativetimeformatConstructor(JSContext *context,
                                                    JSValueConst new_target,
                                                    int argumentCount, JSValueConst *argumentValues)
{
    JSRelativeTimeFormatData *s;
    JSValue object = JS_UNDEFINED;

    s = (JSRelativeTimeFormatData*)jsMallocz(context, sizeof(*s));
    if (!s)
        return JS_EXCEPTION;

    s->locale = context->Strdup(CSTR("en-US"));
    s->numberingSystem = NS_LATN;
    s->style = context->Strdup(CSTR("long"));
    s->numeric = context->Strdup(CSTR("always"));

    {
        char *loc = jsIntlExtractLocale(context, argumentCount, argumentValues);
        if (!loc)
            goto fail;
        jsFree(context, s->locale);
        s->locale = loc;
    }

    /* Save canonical locale with extensions for resolvedOptions, and extract
       numberingSystem from the Unicode extension. */
    {
        char *canonical = NULL;
        if (js_canonicalizeLocaleList_first(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED, &canonical) < 0)
            goto fail;
        s->localeCanonical = canonical;
        if (canonical) {
            char *nanosecondsString = jsIntlLocaleGetNumberingSystem(context, canonical);
            if (nanosecondsString) {
                int ns = jsIntlStringToNumberingSystem(nanosecondsString);
                if (ns != NS_UNKNOWN)
                    s->numberingSystem = ns;
                jsFree(context, nanosecondsString);
            }
        }
    }

    if (argumentCount > 1 && !JS_IsUndefined(argumentValues[1])) {
        JSValue options = context->ToObject(argumentValues[1]);
        if (JS_IsException(options))
            goto fail;
        /* localeMatcher (read for spec order) */
        {
            JSValue v = context->GetPropertyStr(options, CSTR("localeMatcher"));
            if (JS_IsException(v)) {
                context->FreeValue(options);
                goto fail;
            }
            if (!JS_IsUndefined(v)) {
                const char *str = context->ToCStringNZ(v);
                context->FreeValue(v);
                if (!str) {
                    context->FreeValue(options);
                    goto fail;
                }
                if (strcmp(str, "lookup") && strcmp(str, "best fit")) {
                    context->ThrowRangeError("invalid localeMatcher option");
                    context->FreeCString(str);
                    context->FreeValue(options);
                    goto fail;
                }
                context->FreeCString(str);
            } else {
                context->FreeValue(v);
            }
        }
        /* numberingSystem (read for spec order) */
        {
            JSValue v = context->GetPropertyStr(options, CSTR("numberingSystem"));
            if (JS_IsException(v)) {
                context->FreeValue(options);
                goto fail;
            }
            if (!JS_IsUndefined(v)) {
                const char *str = context->ToCStringNZ(v);
                context->FreeValue(v);
                if (!str) {
                    context->FreeValue(options);
                    goto fail;
                }
                if (!isValidLocaleType(str)) {
                    context->ThrowRangeError("invalid numberingSystem option");
                    context->FreeCString(str);
                    context->FreeValue(options);
                    goto fail;
                }
                {
                    int ns = jsIntlStringToNumberingSystem(str);
                    if (ns != NS_UNKNOWN) {
                        s->has_numberingSystem_option = 1;
                        s->numberingSystem = ns;
                    }
                }
                context->FreeCString(str);
            } else {
                context->FreeValue(v);
            }
        }
        {
            JSValue v = context->GetPropertyStr(options, CSTR("style"));
            if (JS_IsException(v)) {
                context->FreeValue(options);
                goto fail;
            }
            if (!JS_IsUndefined(v)) {
                const char *str = context->ToCStringNZ(v);
                context->FreeValue(v);
                if (!str) {
                    context->FreeValue(options);
                    goto fail;
                }
                if (strcmp(str, "long") && strcmp(str, "short") && strcmp(str, "narrow")) {
                    context->ThrowRangeError("invalid style option");
                    context->FreeCString(str);
                    context->FreeValue(options);
                    goto fail;
                }
                jsFree(context, s->style);
                s->style = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                context->FreeCString(str);
                if (!s->style) {
                    context->FreeValue(options);
                    goto fail;
                }
            } else {
                context->FreeValue(v);
            }
        }
        {
            JSValue v = context->GetPropertyStr(options, CSTR("numeric"));
            if (JS_IsException(v)) {
                context->FreeValue(options);
                goto fail;
            }
            if (!JS_IsUndefined(v)) {
                const char *str = context->ToCStringNZ(v);
                context->FreeValue(v);
                if (!str) {
                    context->FreeValue(options);
                    goto fail;
                }
                if (strcmp(str, "always") && strcmp(str, "auto")) {
                    context->ThrowRangeError("invalid numeric option");
                    context->FreeCString(str);
                    context->FreeValue(options);
                    goto fail;
                }
                jsFree(context, s->numeric);
                s->numeric = context->Strdup(CString::FromNul(str, CSTRING_MAX_LEN));
                context->FreeCString(str);
                if (!s->numeric) {
                    context->FreeValue(options);
                    goto fail;
                }
            } else {
                context->FreeValue(v);
            }
        }
        context->FreeValue(options);
    }

    /* Rebuild locale with preserved Unicode extensions */
    if (s->localeCanonical) {
        int preserveNu = 0;

        if (jsIntlLocaleHasKey(s->localeCanonical, "nu")) {
            char *extensionValue = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
            if (extensionValue) {
                int extensionNanoseconds = jsIntlStringToNumberingSystem(extensionValue);
                if (!s->has_numberingSystem_option || extensionNanoseconds == s->numberingSystem)
                    preserveNu = 1;
                jsFree(context, extensionValue);
            }
        }

        if (preserveNu) {
            DynBuf db;
            jsIntlDynamicBufferInitialize(context, &db);
            dynamicBufferPutstr(&db, s->locale);
            dynamicBufferPut(&db, (uint8_t *)"-u", 2);
            {
                char *v = jsIntlLocaleGetUnicodeKey(context, s->localeCanonical, "nu");
                if (v) {
                    dynamicBufferPut(&db, (uint8_t *)"-nu-", 4);
                    dynamicBufferPutstr(&db, v);
                    jsFree(context, v);
                }
            }
            dynamicBufferPut(&db, (uint8_t *)"", 1);
            if (dynamicBufferError(&db)) {
                dynamicBufferFree(&db);
                return JS_EXCEPTION;
            }
            jsFree(context, s->locale);
            s->locale = context->Strdup(CString::FromNul((char *)db.buffer, CSTRING_MAX_LEN));
            dynamicBufferFree(&db);
        }
    }

    object = context->CreateFromConstructor(new_target, jsRelativetimeformatClassId);
    if (JS_IsException(object))
        goto fail;
    JS_SetOpaque(object, s);
    return object;
 fail:
    if (s->locale) jsFree(context, s->locale);
    if (s->localeCanonical) jsFree(context, s->localeCanonical);
    if (s->style) jsFree(context, s->style);
    if (s->numeric) jsFree(context, s->numeric);
    jsFree(context, s);
    context->FreeValue(object);
    return JS_EXCEPTION;
}

static const CString relativetimeformatUnits[] = {
    CSTR("second"), CSTR("minute"), CSTR("hour"), CSTR("day"), CSTR("week"), CSTR("month"), CSTR("quarter"), CSTR("year")
};

static int jsRelativetimeformatValidate(JSContext *context, int argumentCount, JSValueConst *argumentValues,
                                            double *pvalue, char *unitBuffer, int unitBufferSize)
{
    double d;
    int valid = 0;
    int i;
    const char *str;

    /* ToNumber(value) */
    if (context->ToFloat64(&d, argumentValues[0]) < 0)
        return -1;
    if (!isfinite(d))
        return context->ThrowRangeError("invalid value"), -1;
    *pvalue = d;

    /* Validate unit */
    {
        size_t slen;
        str = context->ToCStringLen(&slen, argumentValues[1]);
        if (!str)
            return -1;
        if (strlen(str) != slen) {
            context->FreeCString(str);
            goto invalidUnit;
        }
        pstrcpy(unitBuffer, unitBufferSize, str);
        context->FreeCString(str);
    }

    /* normalize plural forms to singular by stripping trailing 's' */
    {
        int length = (int)strlen(unitBuffer);
        if (length > 0 && unitBuffer[length - 1] == 's') {
            unitBuffer[length - 1] = '\0';
            length--;
        }
    }

    for (i = 0; i < (int)countof(relativetimeformatUnits); i++) {
        if (relativetimeformatUnits[i].EqualsNul(unitBuffer)) {
            valid = 1;
            break;
        }
    }
    if (!valid)
        goto invalidUnit;
    return 0;

invalidUnit:
    return context->ThrowRangeError("invalid unit"), -1;
}

/* --- Relative time formatting helpers --- */

static int relativeTimeFormatUnitIndex(const char *unit)
{
    int i;
    for (i = 0; i < (int)countof(relativetimeformatUnits); i++) {
        if (relativetimeformatUnits[i].EqualsNul(unit))
            return i;
    }
    return -1;
}

static int relativeTimeFormatPluralEn(double n)
{
    double absN = n < 0 ? -n : n;
    if (absN == 1.0) return PLURAL_ONE;
    return PLURAL_OTHER;
}

static int relativeTimeFormatPluralPl(double n)
{
    double absN = n < 0 ? -n : n;
    int int_n = (int)absN;
    if (absN != int_n) return PLURAL_OTHER;
    if (int_n == 1) return PLURAL_ONE;
    if (int_n % 10 >= 2 && int_n % 10 <= 4 && (int_n % 100 < 12 || int_n % 100 > 14))
        return PLURAL_FEW;
    return PLURAL_MANY;
}

/* --- Locale-specific unit tables for RelativeTimeFormat --- */
/* Unit order: second, minute, hour, day, week, month, quarter, year */
/* Each entry: { one, other } */

typedef struct {
    const char *locale;
    const char *longOne[8];
    const char *longOther[8];
    const char *shortOne[8];
    const char *shortOther[8];
    const char *futurePrefix;
    const char *futureSuffix;
    const char *pastPrefix;
    const char *pastSuffix;
} RTFLocaleUnits;

static const RTFLocaleUnits relativeTimeFormatEn = {
    "en",
    {"second","minute","hour","day","week","month","quarter","year"},
    {"seconds","minutes","hours","days","weeks","months","quarters","years"},
    {"sec.","min.","hr.","day","wk.","mo.","qtr.","yr."},
    {"sec.","min.","hr.","days","wk.","mo.","qtrs.","yr."},
    "in ", "", "", " ago"
};

static const RTFLocaleUnits relativeTimeFormatDe = {
    "de",
    {"Sekunde","Minute","Stunde","Tag","Woche","Monat","Quartal","Jahr"},
    {"Sekunden","Minuten","Stunden","Tagen","Wochen","Monaten","Quartalen","Jahren"},
    {"Sek.","Min.","Std.","Tag","Wo.","Mon.","Quart.","J."},
    {"Sek.","Min.","Std.","Tagen","Wo.","Mon.","Quart.","J."},
    "in ", "", "vor ", ""
};

static const RTFLocaleUnits relativeTimeFormatFr = {
    "fr",
    {"seconde","minute","heure","jour","semaine","mois","trimestre","an"},
    {"secondes","minutes","heures","jours","semaines","mois","trimestres","ans"},
    {"s","min","h","j","sem.","mois","trim.","an"},
    {"s","min","h","j","sem.","mois","trim.","ans"},
    "dans ", "", "il y a ", ""
};

static const RTFLocaleUnits relativeTimeFormatEs = {
    "es",
    {"segundo","minuto","hora","día","semana","mes","trimestre","año"},
    {"segundos","minutos","horas","días","semanas","meses","trimestres","años"},
    {"sg","min","h","d","sem.","m.","trim.","a."},
    {"sg","min","h","d","sem.","m.","trim.","a."},
    "dentro de ", "", "hace ", ""
};

static const RTFLocaleUnits relativeTimeFormatJa = {
    "ja",
    {"秒","分","時間","日","週間","か月","四半期","年"},
    {"秒","分","時間","日","週間","か月","四半期","年"},
    {"秒","分","時間","日","週間","か月","四半期","年"},
    {"秒","分","時間","日","週間","か月","四半期","年"},
    "", "後", "", "前"
};

static const RTFLocaleUnits relativeTimeFormatZh = {
    "zh",
    {"秒","分钟","小时","天","周","个月","个季度","年"},
    {"秒","分钟","小时","天","周","个月","个季度","年"},
    {"秒","分钟","小时","天","周","个月","个季度","年"},
    {"秒","分钟","小时","天","周","个月","个季度","年"},
    "", "后", "", "前"
};

static const RTFLocaleUnits relativeTimeFormatPl = {
    "pl",
    {"sekunda","minuta","godzina","dzień","tydzień","miesiąc","kwartał","rok"},
    {"sekundy","minuty","godziny","dni","tygodnie","miesiące","kwartały","lata"},
    {"sek.","min.","godz.","dzień","tydz.","mies.","kw.","r."},
    {"sek.","min.","godz.","dni","tydz.","mies.","kw.","r."},
    "za ", "", "", " temu"
};

static const RTFLocaleUnits relativeTimeFormatRu = {
    "ru",
    {"секунда","минута","час","день","неделя","месяц","квартал","год"},
    {"секунды","минуты","часа","дня","недели","месяца","квартала","года"},
    {"с","мин","ч","д","нед.","мес.","кв.","г."},
    {"с","мин","ч","д","нед.","мес.","кв.","г."},
    "через ", "", "", " назад"
};

static const RTFLocaleUnits relativeTimeFormatPlainTime = {
    "pt",
    {"segundo","minuto","hora","dia","semana","mês","trimestre","ano"},
    {"segundos","minutos","horas","dias","semanas","meses","trimestres","anos"},
    {"seg.","min.","h.","dia","sem.","mês","trim.","a."},
    {"seg.","min.","h.","dias","sem.","meses","trim.","a."},
    "em ", "", "há ", ""
};

static const RTFLocaleUnits relativeTimeFormatKo = {
    "ko",
    {"초","분","시간","일","주","개월","분기","년"},
    {"초","분","시간","일","주","개월","분기","년"},
    {"초","분","시간","일","주","개월","분기","년"},
    {"초","분","시간","일","주","개월","분기","년"},
    "", " 후", "", " 전"
};

static const RTFLocaleUnits relativeTimeFormatIt = {
    "it",
    {"secondo","minuto","ora","giorno","settimana","mese","trimestre","anno"},
    {"secondi","minuti","ore","giorni","settimane","mesi","trimestri","anni"},
    {"s","min","h","g","sett.","mese","trim.","a."},
    {"s","min","h","g","sett.","mesi","trim.","a."},
    "tra ", "", "", " fa"
};

static const RTFLocaleUnits *relativeTimeFormatAllLocales[] = {
    &relativeTimeFormatEn, &relativeTimeFormatDe, &relativeTimeFormatFr, &relativeTimeFormatEs, &relativeTimeFormatJa, &relativeTimeFormatZh, &relativeTimeFormatPl, &relativeTimeFormatRu, &relativeTimeFormatPlainTime, &relativeTimeFormatKo, &relativeTimeFormatIt
};

static const RTFLocaleUnits *relativeTimeFormatFindLocale(const char *locale)
{
    int i;
    for (i = 0; i < (int)countof(relativeTimeFormatAllLocales); i++) {
        if (strstart(locale, relativeTimeFormatAllLocales[i]->locale, NULL))
            return relativeTimeFormatAllLocales[i];
    }
    return &relativeTimeFormatEn;
}

static const char *relativeTimeFormatAutoException(const char *locale, int unitIndex, int ivalue)
{
    if (strstart(locale, "pl", NULL)) return NULL;

    if (strstart(locale, "de", NULL)) {
        if (ivalue == -1) {
            switch (unitIndex) {
            case 3: return "gestern";
            case 4: return "letzte Woche";
            case 5: return "letzten Monat";
            case 7: return "letztes Jahr";
            }
        } else if (ivalue == 1) {
            switch (unitIndex) {
            case 3: return "morgen";
            case 4: return "nächste Woche";
            case 5: return "nächsten Monat";
            case 7: return "nächstes Jahr";
            }
        }
        return NULL;
    }

    if (strstart(locale, "fr", NULL)) {
        if (ivalue == -1) {
            switch (unitIndex) {
            case 3: return "hier";
            case 4: return "la semaine dernière";
            case 5: return "le mois dernier";
            case 7: return "l’année dernière";
            }
        } else if (ivalue == 1) {
            switch (unitIndex) {
            case 3: return "demain";
            case 4: return "la semaine prochaine";
            case 5: return "le mois prochain";
            case 7: return "l’année prochaine";
            }
        }
        return NULL;
    }

    if (strstart(locale, "es", NULL)) {
        if (ivalue == -1) {
            switch (unitIndex) {
            case 3: return "ayer";
            case 4: return "la semana pasada";
            case 5: return "el mes pasado";
            case 7: return "el año pasado";
            }
        } else if (ivalue == 1) {
            switch (unitIndex) {
            case 3: return "mañana";
            case 4: return "la próxima semana";
            case 5: return "el próximo mes";
            case 7: return "el próximo año";
            }
        }
        return NULL;
    }

    if (strstart(locale, "ja", NULL)) {
        if (ivalue == -1) {
            switch (unitIndex) {
            case 3: return "昨日";
            case 4: return "先週";
            case 5: return "先月";
            case 7: return "昨年";
            }
        } else if (ivalue == 1) {
            switch (unitIndex) {
            case 3: return "明日";
            case 4: return "来週";
            case 5: return "来月";
            case 7: return "来年";
            }
        }
        return NULL;
    }

    /* English auto exceptions */
    if (ivalue == 0) {
        switch (unitIndex) {
        case 0: return "now";
        case 1: return "this minute";
        case 2: return "this hour";
        case 3: return "today";
        case 4: return "this week";
        case 5: return "this month";
        case 6: return "this quarter";
        case 7: return "this year";
        }
    } else if (ivalue == 1) {
        switch (unitIndex) {
        case 3: return "tomorrow";
        case 4: return "next week";
        case 5: return "next month";
        case 6: return "next quarter";
        case 7: return "next year";
        }
    } else if (ivalue == -1) {
        switch (unitIndex) {
        case 3: return "yesterday";
        case 4: return "last week";
        case 5: return "last month";
        case 6: return "last quarter";
        case 7: return "last year";
        }
    }
    return NULL;
}

static const char *relativeTimeFormatUnitForm(const char *locale, const char *style, int unitIndex, int plural)
{
    const RTFLocaleUnits *lu = relativeTimeFormatFindLocale(locale);
    int isShort = !strcmp(style, "short");
    int isNarrow = !strcmp(style, "narrow");
    int is_one = (plural == PLURAL_ONE);

    if (strstart(locale, "pl", NULL) && !isShort && !isNarrow) {
        /* Polish has few/many forms not in the simple table */
        switch (unitIndex) {
        case 0:
            if (is_one) return "sekundę";
            if (plural == PLURAL_FEW) return "sekundy";
            if (plural == PLURAL_MANY) return "sekund";
            return "sekundy";
        case 1:
            if (is_one) return "minutę";
            if (plural == PLURAL_FEW) return "minuty";
            if (plural == PLURAL_MANY) return "minut";
            return "minuty";
        case 2:
            if (is_one) return "godzinę";
            if (plural == PLURAL_FEW) return "godziny";
            if (plural == PLURAL_MANY) return "godzin";
            return "godziny";
        case 3:
            if (is_one) return "dzień";
            if (plural == PLURAL_FEW) return "dni";
            if (plural == PLURAL_MANY) return "dni";
            return "dnia";
        case 4:
            if (is_one) return "tydzień";
            if (plural == PLURAL_FEW) return "tygodnie";
            if (plural == PLURAL_MANY) return "tygodni";
            return "tygodnia";
        case 5:
            if (is_one) return "miesiąc";
            if (plural == PLURAL_FEW) return "miesiące";
            if (plural == PLURAL_MANY) return "miesięcy";
            return "miesiąca";
        case 6:
            if (is_one) return "kwartał";
            if (plural == PLURAL_FEW) return "kwartały";
            if (plural == PLURAL_MANY) return "kwartałów";
            return "kwartału";
        case 7:
            if (is_one) return "rok";
            if (plural == PLURAL_FEW) return "lata";
            if (plural == PLURAL_MANY) return "lat";
            return "roku";
        }
        return "";
    }

    if (isNarrow && strstart(locale, "en", NULL)) {
        static const char *enNarrow[8] = {"s","m","h","d","w","mo","q","y"};
        return enNarrow[unitIndex];
    }

    if (isShort || isNarrow) {
        if (strstart(locale, "pl", NULL)) {
            if (unitIndex == 3) {
                if (is_one) return "dzień";
                if (plural == PLURAL_FEW || plural == PLURAL_MANY) return "dni";
                return "dnia";
            }
            if (unitIndex == 4) {
                if (is_one) return isNarrow ? "tydz." : "tydz.";
                return "tyg.";
            }
            if (unitIndex == 7) {
                if (is_one) return "rok";
                if (plural == PLURAL_FEW) return "lata";
                if (plural == PLURAL_MANY) return "lat";
                return "roku";
            }
            if (isNarrow) {
                static const char *plNarrow[8] = {"s","min","g.","d","tyg.","mies.","kw.","lat"};
                return plNarrow[unitIndex];
            } else {
                static const char *plShort[8] = {"sek.","min","godz.","dni","tyg.","mies.","kw.","lat"};
                return plShort[unitIndex];
            }
        }
        return is_one ? lu->shortOne[unitIndex] : lu->shortOther[unitIndex];
    }

    return is_one ? lu->longOne[unitIndex] : lu->longOther[unitIndex];
}

static JSValue relativeTimeFormatFormatNumberValue(JSContext *context, JSRelativeTimeFormatData *s, double value)
{
    JSValue argumentValues[2];
    JSValue returnValue;

    argumentValues[0] = context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN));
    if (JS_IsException(argumentValues[0]))
        return argumentValues[0];

    argumentValues[1] = context->NewObject();
    if (JS_IsException(argumentValues[1])) {
        context->FreeValue(argumentValues[0]);
        return argumentValues[1];
    }

    context->SetPropertyStr(argumentValues[1], CSTR("numberingSystem"), context->NewString(jsIntlNumberingSystemToString(s->numberingSystem)));
    /* Some locales use min2 grouping by default (e.g. Polish) */
    if (strstart(s->locale, "pl", NULL)) {
        context->SetPropertyStr(argumentValues[1], CSTR("useGrouping"), context->NewString(CSTR("min2")));
    }

    returnValue = jsNumberformatFormatNumber(context, value, 2, argumentValues);
    context->FreeValue(argumentValues[0]);
    context->FreeValue(argumentValues[1]);
    return returnValue;
}

static int relativeTimeFormatAddNumberParts(JSContext *context, JSValue array, int *pidx, const char *numberString,
                                CString unitName, const char *decimalSep, const char *groupSep)
{
    const char *p = numberString;
    int decimalLength = decimalSep ? (int)strlen(decimalSep) : 0;
    int groupLength = groupSep ? (int)strlen(groupSep) : 0;
    int inFraction = 0;

    while (*p) {
        if (groupLength > 0 && !memcmp(p, groupSep, (size_t)groupLength)) {
            JSValue part = context->NewObject();
            if (JS_IsException(part)) return -1;
            context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("group")));
            context->SetPropertyStr(part, CSTR("value"), context->NewStringLen(p, (size_t)groupLength));
            context->SetPropertyStr(part, CSTR("unit"), context->NewString(unitName));
            context->DefinePropertyValueUint32(array, (uint32_t)(*pidx)++, part, JS_PROP_C_W_E);
            p += groupLength;
        } else if (decimalLength > 0 && !memcmp(p, decimalSep, (size_t)decimalLength)) {
            JSValue part = context->NewObject();
            if (JS_IsException(part)) return -1;
            context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("decimal")));
            context->SetPropertyStr(part, CSTR("value"), context->NewStringLen(p, (size_t)decimalLength));
            context->SetPropertyStr(part, CSTR("unit"), context->NewString(unitName));
            context->DefinePropertyValueUint32(array, (uint32_t)(*pidx)++, part, JS_PROP_C_W_E);
            p += decimalLength;
            inFraction = 1;
        } else if (*p >= '0' && *p <= '9') {
            const char *start = p;
            while (*p >= '0' && *p <= '9') p++;
            {
                JSValue part = context->NewObject();
                if (JS_IsException(part)) return -1;
                context->SetPropertyStr(part, CSTR("type"), context->NewString(inFraction ? CSTR("fraction") : CSTR("integer")));
                context->SetPropertyStr(part, CSTR("value"), context->NewStringLen(start, (size_t)(p - start)));
                context->SetPropertyStr(part, CSTR("unit"), context->NewString(unitName));
                context->DefinePropertyValueUint32(array, (uint32_t)(*pidx)++, part, JS_PROP_C_W_E);
            }
        } else {
            p++;
        }
    }
    return 0;
}

static JSValue jsRelativetimeformatFormat(JSContext *context, JSValueConst thisValue,
                                             int argumentCount, JSValueConst *argumentValues)
{
    JSRelativeTimeFormatData *s = (JSRelativeTimeFormatData*)context->GetOpaque2(thisValue, jsRelativetimeformatClassId);
    double value;
    char unitBuffer[16];
    JSValue numberValue;
    const char *numberString;
    const char *unitString;
    const char *autoExc;
    const char *futPre, *futSuf, *pastPre, *pastSuf;
    int plural;
    int unitIndex;
    int ivalue;
    DynBuf db;

    if (!s)
        return JS_EXCEPTION;
    if (jsRelativetimeformatValidate(context, argumentCount, argumentValues, &value, unitBuffer, sizeof(unitBuffer)) < 0)
        return JS_EXCEPTION;

    unitIndex = relativeTimeFormatUnitIndex(unitBuffer);
    if (unitIndex < 0)
        return context->ThrowRangeError("invalid unit"), JS_EXCEPTION;

    ivalue = 999;
    if (value == 1.0) ivalue = 1;
    else if (value == -1.0) ivalue = -1;
    else if (value == 0.0) ivalue = 0;

    /* Check auto exceptions */
    if (!strcmp(s->numeric, "auto") && (ivalue == -1 || ivalue == 0 || ivalue == 1)) {
        autoExc = relativeTimeFormatAutoException(s->locale, unitIndex, ivalue);
        if (autoExc)
            return context->NewString(CString::FromNul(autoExc, CSTRING_MAX_LEN));
    }

    /* Determine plural */
    if (strstart(s->locale, "pl", NULL))
        plural = relativeTimeFormatPluralPl(value);
    else
        plural = relativeTimeFormatPluralEn(value);

    unitString = relativeTimeFormatUnitForm(s->locale, s->style, unitIndex, plural);

    {
        const RTFLocaleUnits *lu = relativeTimeFormatFindLocale(s->locale);
        futPre = lu->futurePrefix;
        futSuf = lu->futureSuffix;
        pastPre = lu->pastPrefix;
        pastSuf = lu->pastSuffix;
    }

    /* Format the absolute number */
    {
        double absValue = value < 0 ? -value : value;
        if (value == 0.0) absValue = 0.0;
        numberValue = relativeTimeFormatFormatNumberValue(context, s, absValue);
        if (JS_IsException(numberValue))
            return numberValue;
    }

    numberString = context->ToCString(numberValue);
    if (!numberString) {
        context->FreeValue(numberValue);
        return JS_EXCEPTION;
    }

    jsIntlDynamicBufferInitialize(context, &db);
    if (value > 0 || (value == 0.0 && !signbit(value))) {
        dynamicBufferPutstr(&db, futPre);
        dynamicBufferPutstr(&db, numberString);
        dynamicBufferPutc(&db, ' ');
        dynamicBufferPutstr(&db, unitString);
        dynamicBufferPutstr(&db, futSuf);
    } else {
        dynamicBufferPutstr(&db, pastPre);
        dynamicBufferPutstr(&db, numberString);
        dynamicBufferPutc(&db, ' ');
        dynamicBufferPutstr(&db, unitString);
        dynamicBufferPutstr(&db, pastSuf);
    }
    dynamicBufferPutc(&db, '\0');
    if (dynamicBufferError(&db)) {
        dynamicBufferFree(&db);
        context->FreeCString(numberString);
        context->FreeValue(numberValue);
        return JS_EXCEPTION;
    }

    context->FreeCString(numberString);
    context->FreeValue(numberValue);

    {
        JSValue returnValue = context->NewString(CString::FromNul((const char *)db.buffer, db.size));
        dynamicBufferFree(&db);
        return returnValue;
    }
}

static JSValue js_relativetimeformat_formatToParts(JSContext *context, JSValueConst thisValue,
                                                    int argumentCount, JSValueConst *argumentValues)
{
    JSRelativeTimeFormatData *s = (JSRelativeTimeFormatData*)context->GetOpaque2(thisValue, jsRelativetimeformatClassId);
    double value;
    char unitBuffer[16];
    JSValue array, numberValue;
    const char *numberString;
    const char *unitString;
    const char *autoExc;
    const char *futPre, *futSuf, *pastPre, *pastSuf;
    int plural;
    const LocaleData *ldata;
    int unitIndex;
    int ivalue;
    int index = 0;

    if (!s)
        return JS_EXCEPTION;
    if (jsRelativetimeformatValidate(context, argumentCount, argumentValues, &value, unitBuffer, sizeof(unitBuffer)) < 0)
        return JS_EXCEPTION;

    array = context->NewArray();
    if (JS_IsException(array))
        return array;

    unitIndex = relativeTimeFormatUnitIndex(unitBuffer);
    if (unitIndex < 0) {
        context->FreeValue(array);
        return context->ThrowRangeError("invalid unit"), JS_EXCEPTION;
    }

    ivalue = 999;
    if (value == 1.0) ivalue = 1;
    else if (value == -1.0) ivalue = -1;
    else if (value == 0.0) ivalue = 0;

    /* Check auto exceptions */
    if (!strcmp(s->numeric, "auto") && (ivalue == -1 || ivalue == 0 || ivalue == 1)) {
        autoExc = relativeTimeFormatAutoException(s->locale, unitIndex, ivalue);
        if (autoExc) {
            JSValue part = context->NewObject();
            if (JS_IsException(part)) {
                context->FreeValue(array);
                return part;
            }
            context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("literal")));
            context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(autoExc, CSTRING_MAX_LEN)));
            context->DefinePropertyValueUint32(array, (uint32_t)index++, part, JS_PROP_C_W_E);
            return array;
        }
    }

    /* Determine plural */
    if (strstart(s->locale, "pl", NULL))
        plural = relativeTimeFormatPluralPl(value);
    else
        plural = relativeTimeFormatPluralEn(value);

    unitString = relativeTimeFormatUnitForm(s->locale, s->style, unitIndex, plural);
    ldata = jsIntlFindLocaleData(s->locale);

    {
        const RTFLocaleUnits *lu = relativeTimeFormatFindLocale(s->locale);
        futPre = lu->futurePrefix;
        futSuf = lu->futureSuffix;
        pastPre = lu->pastPrefix;
        pastSuf = lu->pastSuffix;
    }

    /* Format the absolute number */
    {
        double absValue = value < 0 ? -value : value;
        if (value == 0.0) absValue = 0.0;
        numberValue = relativeTimeFormatFormatNumberValue(context, s, absValue);
        if (JS_IsException(numberValue)) {
            context->FreeValue(array);
            return numberValue;
        }
    }

    numberString = context->ToCString(numberValue);
    if (!numberString) {
        context->FreeValue(numberValue);
        context->FreeValue(array);
        return JS_EXCEPTION;
    }

    if (value > 0 || (value == 0.0 && !signbit(value))) {
        if (futPre[0]) {
            JSValue part = context->NewObject();
            if (!JS_IsException(part)) {
                context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("literal")));
                context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(futPre, CSTRING_MAX_LEN)));
                context->DefinePropertyValueUint32(array, (uint32_t)index++, part, JS_PROP_C_W_E);
            }
        }
        if (relativeTimeFormatAddNumberParts(context, array, &index, numberString, CString::FromNul(unitBuffer, CSTRING_MAX_LEN),
                                 NS_DECIMAL(ldata->symbols), NS_GROUP(ldata->symbols)) < 0) {
            context->FreeCString(numberString);
            context->FreeValue(numberValue);
            context->FreeValue(array);
            return JS_EXCEPTION;
        }
        {
            char litBuffer[64];
            snprintf(litBuffer, sizeof(litBuffer), " %s%s", unitString, futSuf);
            {
                JSValue part = context->NewObject();
                if (!JS_IsException(part)) {
                    context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("literal")));
                    context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromArray(litBuffer)));
                    context->DefinePropertyValueUint32(array, (uint32_t)index++, part, JS_PROP_C_W_E);
                }
            }
        }
    } else {
        if (pastPre[0]) {
            JSValue part = context->NewObject();
            if (!JS_IsException(part)) {
                context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("literal")));
                context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromNul(pastPre, CSTRING_MAX_LEN)));
                context->DefinePropertyValueUint32(array, (uint32_t)index++, part, JS_PROP_C_W_E);
            }
        }
        if (relativeTimeFormatAddNumberParts(context, array, &index, numberString, CString::FromNul(unitBuffer, CSTRING_MAX_LEN),
                                 NS_DECIMAL(ldata->symbols), NS_GROUP(ldata->symbols)) < 0) {
            context->FreeCString(numberString);
            context->FreeValue(numberValue);
            context->FreeValue(array);
            return JS_EXCEPTION;
        }
        {
            char litBuffer[64];
            snprintf(litBuffer, sizeof(litBuffer), " %s%s", unitString, pastSuf);
            {
                JSValue part = context->NewObject();
                if (!JS_IsException(part)) {
                    context->SetPropertyStr(part, CSTR("type"), context->NewString(CSTR("literal")));
                    context->SetPropertyStr(part, CSTR("value"), context->NewString(CString::FromArray(litBuffer)));
                    context->DefinePropertyValueUint32(array, (uint32_t)index++, part, JS_PROP_C_W_E);
                }
            }
        }
    }

    context->FreeCString(numberString);
    context->FreeValue(numberValue);
    return array;
}

static JSValue js_relativetimeformat_resolvedOptions(JSContext *context, JSValueConst thisValue,
                                                      int argumentCount, JSValueConst *argumentValues)
{
    JSValue object;
    JSRelativeTimeFormatData *s = (JSRelativeTimeFormatData*)context->GetOpaque2(thisValue, jsRelativetimeformatClassId);
    if (!s)
        return JS_EXCEPTION;

    object = context->NewObject();
    if (JS_IsException(object))
        return JS_EXCEPTION;

    context->DefinePropertyValueStr(object, CSTR("locale"),
                               context->NewString(CString::FromNul(s->locale, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("style"),
                               context->NewString(CString::FromNul(s->style, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("numeric"),
                               context->NewString(CString::FromNul(s->numeric, CSTRING_MAX_LEN)), JS_PROP_C_W_E);
    context->DefinePropertyValueStr(object, CSTR("numberingSystem"),
                               context->NewString(jsIntlNumberingSystemToString(s->numberingSystem)), JS_PROP_C_W_E);

    return object;
}

static JSValue js_relativetimeformat_supportedLocalesOf(JSContext *context, JSValueConst thisValue,
                                                   int argumentCount, JSValueConst *argumentValues)
{
    return js_intl_supportedLocalesOf(context, thisValue, argumentCount, argumentValues);
}

static const JSCFunctionListEntry jsRelativetimeformatPrototypeFunctions[] = {
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Intl.RelativeTimeFormat", JS_PROP_CONFIGURABLE),
    JS_CFUNC_DEF("format", 2, jsRelativetimeformatFormat),
    JS_CFUNC_DEF("formatToParts", 2, js_relativetimeformat_formatToParts),
    JS_CFUNC_DEF("resolvedOptions", 0, js_relativetimeformat_resolvedOptions),
};

static const JSCFunctionListEntry jsRelativetimeformatStaticFunctions[] = {
    JS_CFUNC_DEF("supportedLocalesOf", 1, js_relativetimeformat_supportedLocalesOf),
};

int jsAddRelativetimeformat(JSContext *context, JSValue intlObject)
{
    JS_NewClassID(&jsRelativetimeformatClassId, context->GetRuntime()->GetRuntimePal());
    context->GetRuntime()->NewClass(jsRelativetimeformatClassId, &jsRelativetimeformatClass);

    if (JS_IsException(jsIntlNewConstructor(context, intlObject,
                                                -1,
                                                jsRelativetimeformatClassId, CSTR("RelativeTimeFormat"),
                                                (JSCFunction *)jsRelativetimeformatConstructor, 0,
                                                JS_CFUNC_constructor, 0,
                                                jsRelativetimeformatStaticFunctions, countof(jsRelativetimeformatStaticFunctions),
                                                jsRelativetimeformatPrototypeFunctions, countof(jsRelativetimeformatPrototypeFunctions))))
        return -1;

    return 0;
}
