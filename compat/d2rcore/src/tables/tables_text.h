/*
 * tables_text.h — Namespaced string lookup other groups may use.
 *
 * SPDX-License-Identifier: LGPL-3.0-or-later
 */

#ifndef OL_CR_TABLES_TEXT_H
#define OL_CR_TABLES_TEXT_H

namespace ol::cr::tables {

/* The text of ns:key, or of key when it is already qualified; null when the store lacks it. */
const char* text_lookup(const char* ns, const char* key, bool platform);
const char* missing_text();

} // namespace ol::cr::tables

#endif
