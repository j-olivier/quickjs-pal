/*
 * QuickJS Temporal.Now implementation (minimal)
 */

#include <time.h>

#include "internal.h"
#include "util/cutils.h"
#include "temporal_private.h"

static int nowGetSystemTime(JSContext *context, JSTimeSpec *ts)
{
    JSPalTime t;
    jspal_get_time(context->GetRuntime()->GetRuntimePal(), &t);
    ts->secs = t.tv_sec;
    ts->nsecs = (uint32_t)t.tv_usec * 1000;
    return 0;
}

/* Temporal.Now.instant() */
static JSValue jsNowInstant(JSContext *context, JSValueConst thisValue,
                               int argumentCount, JSValueConst *argumentValues)
{
    (void)argumentCount;
    (void)argumentValues;
    (void)thisValue;
    JSTimeSpec ts;
    if (nowGetSystemTime(context, &ts) < 0)
        return context->ThrowInternalError("cannot get system time");
    return jsCreateInstant(context, &ts);
}

/* Get canonical timezone string. Returns a newly allocated C string
   that must be freed with js_free, or NULL on error/exception. */
static char *nowGetCanonicalTimezone(JSContext *context, JSValueConst value)
{
    const char *str;
    char buffer[64];
    int64_t offsetNanoseconds;
    int returnValue;

    if (JS_IsUndefined(value)) {
        char tz[TI_TIMEZONE_BUF_SIZE];
        tiGetDefaultTimezone(tz, sizeof(tz));
        return context->Strdup(CString::FromNul(tz, CSTRING_MAX_LEN));
    }

    if (!JS_IsString(value)) {
        context->ThrowTypeError("invalid time zone");
        return NULL;
    }

    str = context->ToCString(value);
    if (!str)
        return NULL;

    returnValue = tiParseTemporalTimezoneString(str, &offsetNanoseconds);
    if (returnValue < 0) {
        context->FreeCString(str);
        context->ThrowRangeError("invalid time zone");
        return NULL;
    }

    if (tiCanonicalizeTimezoneIdentifier(str, offsetNanoseconds, buffer, sizeof(buffer)) < 0) {
        context->FreeCString(str);
        context->ThrowRangeError("invalid time zone");
        return NULL;
    }

    context->FreeCString(str);
    return context->Strdup(CString::FromNul(buffer, CSTRING_MAX_LEN));
}

/* Temporal.Now.plainDateISO(timeZone) */
static JSValue js_now_plainDateISO(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSTimeSpec ts;
    int64_t year;
    int month, day;
    char *timeZoneString;

    timeZoneString = nowGetCanonicalTimezone(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    if (!timeZoneString)
        return JS_EXCEPTION;

    if (nowGetSystemTime(context, &ts) < 0) {
        jsFree(context, timeZoneString);
        return context->ThrowInternalError("cannot get system time");
    }

    tiZoneddatetimeToLocal(timeZoneString, ts.secs, (int)ts.nsecs,
                               &year, &month, &day, NULL, NULL, NULL, NULL, NULL, NULL);
    jsFree(context, timeZoneString);
    return jsCreatePlaindate(context, (int)year, month, day);
}

/* Temporal.Now.plainTimeISO(timeZone) */
static JSValue js_now_plainTimeISO(JSContext *context, JSValueConst thisValue,
                                    int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSTimeSpec ts;
    JSPlainTimeData pt = {0};
    char *timeZoneString;

    timeZoneString = nowGetCanonicalTimezone(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    if (!timeZoneString)
        return JS_EXCEPTION;

    if (nowGetSystemTime(context, &ts) < 0) {
        jsFree(context, timeZoneString);
        return context->ThrowInternalError("cannot get system time");
    }

    tiZoneddatetimeToLocal(timeZoneString, ts.secs, (int)ts.nsecs,
                               NULL, NULL, NULL,
                               &pt.hour, &pt.minute, &pt.second,
                               &pt.millisecond, &pt.microsecond, &pt.nanosecond);
    jsFree(context, timeZoneString);
    return jsCreatePlaintime(context, &pt);
}

/* Temporal.Now.plainDateTimeISO(timeZone) */
static JSValue js_now_plainDateTimeISO(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSTimeSpec ts;
    int64_t year;
    int month, day, hour, minute, second, ms, us, ns;
    char *timeZoneString;

    timeZoneString = nowGetCanonicalTimezone(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    if (!timeZoneString)
        return JS_EXCEPTION;

    if (nowGetSystemTime(context, &ts) < 0) {
        jsFree(context, timeZoneString);
        return context->ThrowInternalError("cannot get system time");
    }

    tiZoneddatetimeToLocal(timeZoneString, ts.secs, (int)ts.nsecs,
                               &year, &month, &day,
                               &hour, &minute, &second,
                               &ms, &us, &ns);
    jsFree(context, timeZoneString);
    return jsCreatePlaindatetime(context, (int)year, month, day,
                                    hour, minute, second, ms, us, ns);
}

/* Temporal.Now.zonedDateTimeISO([timeZone]) */
static JSValue js_now_zonedDateTimeISO(JSContext *context, JSValueConst thisValue,
                                        int argumentCount, JSValueConst *argumentValues)
{
    (void)thisValue;
    JSTimeSpec ts;
    JSValue result;
    char *timeZoneString;

    timeZoneString = nowGetCanonicalTimezone(context, argumentCount > 0 ? argumentValues[0] : JS_UNDEFINED);
    if (!timeZoneString)
        return JS_EXCEPTION;

    if (nowGetSystemTime(context, &ts) < 0) {
        jsFree(context, timeZoneString);
        return context->ThrowInternalError("cannot get system time");
    }

    result = jsCreateZoneddatetime(context, &ts, timeZoneString, CAL_ISO8601);
    jsFree(context, timeZoneString);
    return result;
}

/* Temporal.Now.timeZoneId() */
static JSValue js_now_timeZoneId(JSContext *context, JSValueConst thisValue,
                                  int argumentCount, JSValueConst *argumentValues)
{
    (void)context;
    (void)thisValue;
    JSValue r;
    char tz[TI_TIMEZONE_BUF_SIZE];
    (void)argumentCount; (void)argumentValues;
    tiGetDefaultTimezone(tz, sizeof(tz));
    r = context->NewString(CString::FromArray(tz));
    return r;
}

static const JSCFunctionListEntry jsNowFunctions[] = {
    JS_CFUNC_DEF("instant", 0, jsNowInstant),
    JS_CFUNC_DEF("plainDateISO", 0, js_now_plainDateISO),
    JS_CFUNC_DEF("plainDateTimeISO", 0, js_now_plainDateTimeISO),
    JS_CFUNC_DEF("plainTimeISO", 0, js_now_plainTimeISO),
    JS_CFUNC_DEF("zonedDateTimeISO", 0, js_now_zonedDateTimeISO),
    JS_CFUNC_DEF("timeZoneId", 0, js_now_timeZoneId),
    JS_PROP_STRING_DEF("[Symbol.toStringTag]", "Temporal.Now", JS_PROP_CONFIGURABLE),
};

int jsAddNow(JSContext *context, JSValue temporalObject)
{
    JSValue nowObject;
    nowObject = context->NewObject();
    if (JS_IsException(nowObject))
        return -1;
    if (context->SetPropertyFunctionList(nowObject, jsNowFunctions,
                                    countof(jsNowFunctions)) < 0) {
        context->FreeValue(nowObject);
        return -1;
    }
    if (context->DefinePropertyValueStr(temporalObject, CSTR("Now"), nowObject,
                                   JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {
        context->FreeValue(nowObject);
        return -1;
    }
    return 0;
}
