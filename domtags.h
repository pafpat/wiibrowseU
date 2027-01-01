// litehtml fait de <script>, <title> et <style> des elements invisibles au DOM (ni attributs, ni recherche).
// Les scripts des pages les cherchent : ils deviennent des balises ordinaires, masquees par la feuille de base.
#pragma once
#include <litehtml.h>
#include <litehtml/html_tag.h>
#include <cstring>

struct StyleTag : litehtml::html_tag {
    using litehtml::html_tag::html_tag;
    void parse_attributes() override { // la feuille de style s'applique comme avant
        std::string text;
        for (const auto &child : children()) child->get_text(text);
        get_document()->add_stylesheet(text.c_str(), nullptr, get_attr("media"));
        litehtml::html_tag::parse_attributes();
    }
};

static litehtml::element::ptr domTag(const char *tag, const litehtml::document::ptr &document) {
    if (!strcmp(tag, "style")) return std::make_shared<StyleTag>(document);
    if (!strcmp(tag, "script") || !strcmp(tag, "title")) return std::make_shared<litehtml::html_tag>(document);
    return nullptr;
}
