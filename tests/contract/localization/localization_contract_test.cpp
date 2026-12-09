/*
 * Contract tests: Open API v1 localization service.
 *
 * Tests lookupKey [TT-09], registerStrings/unregisterStrings with rollback
 * [TT-10], getString, getStringByKey, getLocale.
 *
 * Build: g++ -std=c++20 -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined
 *        -I<sdk/include> -I<services/localization/v1/include>
 *        localization_contract_test.cpp localization_v1.cpp -o loc_test -lpthread
 */

#include <openloader/localization/v1/localization_v1.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace openloader::localization::v1;

static int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "%s(%d): CHECK failed: %s\n", __FILE__,       \
                         __LINE__, #cond);                                     \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

#define CHECK_OK(expr) CHECK(OL_SUCCEEDED(expr))
#define CHECK_ERR(expr, code) CHECK((expr) == (code))

static ol_plugin make_plugin(uint64_t id) {
    return ol_plugin{id};
}

static std::string read_string(const ol_localization_api* api, ol_plugin self,
                               uint32_t id) {
    char buf[256];
    size_t len = 0;
    ol_result rc = api->getString(self, id, nullptr, buf, sizeof(buf), &len);
    if (OL_FAILED(rc)) return "<NOT_FOUND>";
    return std::string(buf, len);
}

static std::string read_key(const ol_localization_api* api, ol_plugin self,
                             const char* key) {
    char buf[256];
    size_t len = 0;
    ol_result rc =
        api->getStringByKey(self, key, nullptr, buf, sizeof(buf), &len);
    if (OL_FAILED(rc)) return "<NOT_FOUND>";
    return std::string(buf, len);
}

static void test_base_strings() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({
        {1, "greeting", "Hello"},
        {2, "farewell", "Goodbye"},
    });

    auto* api = svc.Table();
    ol_plugin p = make_plugin(100);

    uint32_t id = 0;
    CHECK_OK(api->lookupKey(p, "greeting", &id));
    CHECK(id == 1);

    CHECK_OK(api->lookupKey(p, "farewell", &id));
    CHECK(id == 2);

    CHECK_ERR(api->lookupKey(p, "unknown", &id), OL_ERR_NOT_FOUND);

    CHECK(read_string(api, p, 1) == "Hello");
    CHECK(read_string(api, p, 2) == "Goodbye");

    CHECK(read_key(api, p, "greeting") == "Hello");
    CHECK(read_key(api, p, "farewell") == "Goodbye");
    CHECK(read_key(api, p, "unknown") == "unknown");

    char locale[32];
    size_t len = 0;
    CHECK_OK(api->getLocale(p, locale, sizeof(locale), &len));
    CHECK(std::string(locale, len) == "enUS");

    std::printf("PASS test_base_strings\n");
}

static void test_register_and_lookup() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{1, "stock", "Original"}});

    auto* api = svc.Table();
    ol_plugin p = make_plugin(200);

    ol_string_entry entries[2];
    entries[0].structSize = OL_STRING_ENTRY_V1_SIZE;
    entries[0].flags = 0;
    entries[0].key = "plugin.hello";
    entries[0].locale = nullptr;
    entries[0].text = "Plugin Hello";

    entries[1].structSize = OL_STRING_ENTRY_V1_SIZE;
    entries[1].flags = 0;
    entries[1].key = "plugin.world";
    entries[1].locale = nullptr;
    entries[1].text = "Plugin World";

    uint32_t ids[2] = {};
    ol_string_batch batch = {};
    CHECK_OK(api->registerStrings(p, entries, 2, ids, &batch));
    CHECK(ids[0] != 0);
    CHECK(ids[1] != 0);
    CHECK(!OL_HANDLE_IS_NULL(batch));

    uint32_t lookupId = 0;
    CHECK_OK(api->lookupKey(p, "plugin.hello", &lookupId));
    CHECK(lookupId == ids[0]);

    CHECK(read_key(api, p, "plugin.hello") == "Plugin Hello");
    CHECK(read_key(api, p, "plugin.world") == "Plugin World");
    CHECK(read_string(api, p, ids[0]) == "Plugin Hello");

    std::printf("PASS test_register_and_lookup\n");
}

static void test_override_and_rollback() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{1, "msg", "Base"}});

    auto* api = svc.Table();
    ol_plugin p1 = make_plugin(300);
    ol_plugin p2 = make_plugin(400);

    CHECK(read_key(api, p1, "msg") == "Base");

    ol_string_entry e1;
    e1.structSize = OL_STRING_ENTRY_V1_SIZE;
    e1.flags = OL_STRING_FLAG_OVERRIDE;
    e1.key = "msg";
    e1.locale = nullptr;
    e1.text = "Override-1";

    ol_string_batch batch1 = {};
    CHECK_OK(api->registerStrings(p1, &e1, 1, nullptr, &batch1));
    CHECK(read_key(api, p1, "msg") == "Override-1");

    ol_string_entry e2;
    e2.structSize = OL_STRING_ENTRY_V1_SIZE;
    e2.flags = OL_STRING_FLAG_OVERRIDE;
    e2.key = "msg";
    e2.locale = nullptr;
    e2.text = "Override-2";

    ol_string_batch batch2 = {};
    CHECK_OK(api->registerStrings(p2, &e2, 1, nullptr, &batch2));
    CHECK(read_key(api, p2, "msg") == "Override-2");

    CHECK_OK(api->unregisterStrings(p2, batch2));
    CHECK(read_key(api, p1, "msg") == "Override-1");

    CHECK_OK(api->unregisterStrings(p1, batch1));
    CHECK(read_key(api, p1, "msg") == "Base");

    std::printf("PASS test_override_and_rollback\n");
}

static void test_rollback_any_order() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{1, "key", "Base"}});

    auto* api = svc.Table();
    ol_plugin p1 = make_plugin(500);
    ol_plugin p2 = make_plugin(600);

    ol_string_entry e;
    e.structSize = OL_STRING_ENTRY_V1_SIZE;
    e.flags = OL_STRING_FLAG_OVERRIDE;
    e.key = "key";
    e.locale = nullptr;

    e.text = "A";
    ol_string_batch batchA = {};
    CHECK_OK(api->registerStrings(p1, &e, 1, nullptr, &batchA));

    e.text = "B";
    ol_string_batch batchB = {};
    CHECK_OK(api->registerStrings(p2, &e, 1, nullptr, &batchB));

    CHECK(read_key(api, p1, "key") == "B");

    CHECK_OK(api->unregisterStrings(p1, batchA));
    CHECK(read_key(api, p1, "key") == "B");

    CHECK_OK(api->unregisterStrings(p2, batchB));
    CHECK(read_key(api, p1, "key") == "Base");

    std::printf("PASS test_rollback_any_order\n");
}

static void test_conflict_without_override() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{1, "stock", "Original"}});

    auto* api = svc.Table();
    ol_plugin p = make_plugin(700);

    ol_string_entry e;
    e.structSize = OL_STRING_ENTRY_V1_SIZE;
    e.flags = 0;
    e.key = "stock";
    e.locale = nullptr;
    e.text = "Replaced";

    ol_string_batch batch = {};
    CHECK_ERR(api->registerStrings(p, &e, 1, nullptr, &batch), OL_ERR_CONFLICT);
    CHECK(read_key(api, p, "stock") == "Original");

    std::printf("PASS test_conflict_without_override\n");
}

static void test_plugin_unload_cleanup() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{1, "msg", "Base"}});

    auto* api = svc.Table();
    ol_plugin p = make_plugin(800);

    ol_string_entry e;
    e.structSize = OL_STRING_ENTRY_V1_SIZE;
    e.flags = OL_STRING_FLAG_OVERRIDE;
    e.key = "msg";
    e.locale = nullptr;
    e.text = "Plugin";

    ol_string_batch batch = {};
    CHECK_OK(api->registerStrings(p, &e, 1, nullptr, &batch));
    CHECK(read_key(api, p, "msg") == "Plugin");

    svc.OnPluginUnload(p);
    CHECK(read_key(api, p, "msg") == "Base");

    CHECK_ERR(api->unregisterStrings(p, batch), OL_ERR_STALE_HANDLE);

    std::printf("PASS test_plugin_unload_cleanup\n");
}

static void test_ids_stay_reserved() {
    LocalizationService svc;
    svc.SetLocale("enUS");

    auto* api = svc.Table();
    ol_plugin p = make_plugin(900);

    ol_string_entry e;
    e.structSize = OL_STRING_ENTRY_V1_SIZE;
    e.flags = 0;
    e.key = "new.key";
    e.locale = nullptr;
    e.text = "Value";

    uint32_t id = 0;
    ol_string_batch batch = {};
    CHECK_OK(api->registerStrings(p, &e, 1, &id, &batch));
    CHECK(id != 0);

    CHECK_OK(api->unregisterStrings(p, batch));

    uint32_t lookupId = 0;
    CHECK_OK(api->lookupKey(p, "new.key", &lookupId));
    CHECK(lookupId == id);

    std::printf("PASS test_ids_stay_reserved\n");
}

static void test_null_args() {
    LocalizationService svc;
    auto* api = svc.Table();
    ol_plugin p = make_plugin(1000);

    CHECK_ERR(api->lookupKey(p, nullptr, nullptr), OL_ERR_INVALID_ARG);
    CHECK_ERR(api->getString(p, 0, nullptr, nullptr, 0, nullptr), OL_ERR_NOT_FOUND);
    CHECK_ERR(api->getStringByKey(p, nullptr, nullptr, nullptr, 0, nullptr), OL_ERR_INVALID_ARG);
    CHECK_ERR(api->registerStrings(p, nullptr, 0, nullptr, nullptr), OL_ERR_INVALID_ARG);

    ol_string_batch b = {};
    CHECK_ERR(api->unregisterStrings(p, b), OL_ERR_INVALID_ARG);

    std::printf("PASS test_null_args\n");
}

static void test_buffer_too_small() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{1, "long", "A long text string for testing"}});

    auto* api = svc.Table();
    ol_plugin p = make_plugin(1100);

    char buf[4];
    size_t len = 0;
    CHECK_ERR(api->getString(p, 1, nullptr, buf, sizeof(buf), &len),
              OL_ERR_BUFFER_TOO_SMALL);
    CHECK(len == std::strlen("A long text string for testing"));

    std::printf("PASS test_buffer_too_small\n");
}

static void test_batch_all_or_nothing() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{1, "existing", "Original"}});

    auto* api = svc.Table();
    ol_plugin p = make_plugin(1200);

    ol_string_entry entries[2];
    entries[0].structSize = OL_STRING_ENTRY_V1_SIZE;
    entries[0].flags = 0;
    entries[0].key = "new.ok";
    entries[0].locale = nullptr;
    entries[0].text = "OK";

    entries[1].structSize = OL_STRING_ENTRY_V1_SIZE;
    entries[1].flags = 0;
    entries[1].key = "existing";
    entries[1].locale = nullptr;
    entries[1].text = "Conflict";

    ol_string_batch batch = {};
    CHECK_ERR(api->registerStrings(p, entries, 2, nullptr, &batch),
              OL_ERR_CONFLICT);
    uint32_t id = 0;
    CHECK_ERR(api->lookupKey(p, "new.ok", &id), OL_ERR_NOT_FOUND);
    CHECK(read_key(api, p, "existing") == "Original");

    std::printf("PASS test_batch_all_or_nothing\n");
}

static std::string read_key_in(const ol_localization_api* api, ol_plugin self,
                               const char* key, const char* locale) {
    char buf[256];
    size_t len = 0;
    ol_result rc =
        api->getStringByKey(self, key, locale, buf, sizeof(buf), &len);
    if (OL_FAILED(rc)) return "<NOT_FOUND>";
    return std::string(buf, len);
}

static ol_string_entry make_entry(const char* key, const char* locale,
                                  const char* text, uint32_t flags = 0) {
    ol_string_entry entry {};
    entry.structSize = OL_STRING_ENTRY_V1_SIZE;
    entry.flags = flags;
    entry.key = key;
    entry.locale = locale;
    entry.text = text;
    return entry;
}

static void test_multi_locale_lookup() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    auto* api = svc.Table();
    ol_plugin p = make_plugin(1300);

    // Same key, two locales, one batch: no conflict, one id.
    ol_string_entry entries[2] = {make_entry("greet.hello", "enUS", "Hello"),
                                  make_entry("greet.hello", "deDE", "Hallo")};
    uint32_t ids[2] = {0, 0};
    ol_string_batch batch = {};
    CHECK_OK(api->registerStrings(p, entries, 2, ids, &batch));
    CHECK(ids[0] != 0 && ids[0] == ids[1]);

    CHECK(read_key_in(api, p, "greet.hello", "enUS") == "Hello");
    CHECK(read_key_in(api, p, "greet.hello", "deDE") == "Hallo");
    // NULL and "" = the current locale (enUS).
    CHECK(read_key_in(api, p, "greet.hello", nullptr) == "Hello");
    CHECK(read_key_in(api, p, "greet.hello", "") == "Hello");
    // A locale with no text falls back to the key.
    CHECK(read_key_in(api, p, "greet.hello", "frFR") == "greet.hello");

    char buf[64];
    size_t len = 0;
    CHECK_OK(api->getString(p, ids[0], "deDE", buf, sizeof(buf), &len));
    CHECK(std::string(buf, len) == "Hallo");

    svc.SetLocale("deDE");
    CHECK(read_key_in(api, p, "greet.hello", nullptr) == "Hallo");

    // Same (key, locale) again without OVERRIDE conflicts; another locale does not.
    ol_string_entry dup = make_entry("greet.hello", "deDE", "Servus");
    ol_string_batch b2 = {};
    CHECK_ERR(api->registerStrings(p, &dup, 1, nullptr, &b2), OL_ERR_CONFLICT);
    ol_string_entry fr = make_entry("greet.hello", "frFR", "Bonjour");
    ol_string_batch b3 = {};
    CHECK_OK(api->registerStrings(p, &fr, 1, nullptr, &b3));
    CHECK(read_key_in(api, p, "greet.hello", "frFR") == "Bonjour");

    // An all-locale entry overlaps every locale.
    ol_string_entry all = make_entry("greet.hello", nullptr, "Hi");
    ol_string_batch b4 = {};
    CHECK_ERR(api->registerStrings(p, &all, 1, nullptr, &b4), OL_ERR_CONFLICT);

    // Duplicate (key, locale) inside one batch conflicts and adds nothing.
    ol_string_entry twice[2] = {make_entry("greet.bye", "enUS", "Bye"),
                                make_entry("greet.bye", "enUS", "Bye2")};
    ol_string_batch b5 = {};
    CHECK_ERR(api->registerStrings(p, twice, 2, nullptr, &b5), OL_ERR_CONFLICT);
    uint32_t id = 0;
    CHECK_ERR(api->lookupKey(p, "greet.bye", &id), OL_ERR_NOT_FOUND);

    std::printf("PASS test_multi_locale_lookup\n");
}

static void test_multi_locale_rollback() {
    LocalizationService svc;
    svc.SetLocale("enUS");
    svc.SetBaseStrings({{7, "menu.start", "Start"}});
    auto* api = svc.Table();
    ol_plugin p1 = make_plugin(1400);
    ol_plugin p2 = make_plugin(1401);

    // p1 overrides deDE only; enUS still shows the base game.
    ol_string_entry de = make_entry("menu.start", "deDE", "Anfangen",
                                    OL_STRING_FLAG_OVERRIDE);
    ol_string_batch b1 = {};
    CHECK_OK(api->registerStrings(p1, &de, 1, nullptr, &b1));
    CHECK(read_key_in(api, p1, "menu.start", "deDE") == "Anfangen");
    CHECK(read_key_in(api, p1, "menu.start", "enUS") == "Start");

    // p2 overrides both locales in one batch.
    ol_string_entry both[2] = {
        make_entry("menu.start", "deDE", "Los", OL_STRING_FLAG_OVERRIDE),
        make_entry("menu.start", "enUS", "Go", OL_STRING_FLAG_OVERRIDE)};
    ol_string_batch b2 = {};
    CHECK_OK(api->registerStrings(p2, both, 2, nullptr, &b2));
    CHECK(read_key_in(api, p2, "menu.start", "deDE") == "Los");
    CHECK(read_key_in(api, p2, "menu.start", "enUS") == "Go");

    // Remove the lower batch first: p2 still wins both locales.
    CHECK_OK(api->unregisterStrings(p1, b1));
    CHECK(read_key_in(api, p2, "menu.start", "deDE") == "Los");
    CHECK(read_key_in(api, p2, "menu.start", "enUS") == "Go");

    // Removing p2 drops every layer of that batch for the key.
    CHECK_OK(api->unregisterStrings(p2, b2));
    CHECK(read_key_in(api, p2, "menu.start", "deDE") == "Start");
    CHECK(read_key_in(api, p2, "menu.start", "enUS") == "Start");

    std::printf("PASS test_multi_locale_rollback\n");
}

int main() {
    test_base_strings();
    test_register_and_lookup();
    test_override_and_rollback();
    test_rollback_any_order();
    test_conflict_without_override();
    test_plugin_unload_cleanup();
    test_ids_stay_reserved();
    test_null_args();
    test_buffer_too_small();
    test_batch_all_or_nothing();
    test_multi_locale_lookup();
    test_multi_locale_rollback();

    if (g_failures == 0) {
        std::printf("OK: all localization contract tests passed\n");
    } else {
        std::printf("FAILED: %d localization contract test(s) failed\n",
                    g_failures);
    }
    return g_failures == 0 ? 0 : 1;
}
