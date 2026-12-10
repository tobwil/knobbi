// The whole article behind a link, for the reader (feeds give only a teaser).
#pragma once

#define ARTICLE_MAX 6144  // bytes of text kept; the reader scrolls through it

// Loads url in the background and hands the text to ui_reader_article(gen, text); NULL when the
// page has no article text. A newer call wins: the older result still arrives with its own gen.
void article_load(const char *url, int gen);
