# wwwiiu : ajoute document::restyle() a litehtml, pour que les changements faits par JavaScript s'affichent
file(READ "${litehtml_SOURCE_DIR}/include/litehtml/document.h" doc_h)
if(NOT doc_h MATCHES "void restyle")
    string(REPLACE "void append_children_from_string(" "void restyle();\n        void append_children_from_string(" doc_h "${doc_h}")
    file(WRITE "${litehtml_SOURCE_DIR}/include/litehtml/document.h" "${doc_h}")
    file(APPEND "${litehtml_SOURCE_DIR}/src/document.cpp" [==[

namespace litehtml
{
    void document::restyle()
    {
        if(!m_root)
        {
            return;
        }
        std::vector<element::ptr> todo{m_root};
        while(!todo.empty())
        {
            element::ptr el = todo.back();
            todo.pop_back();
            el->m_used_styles.clear();
            el->refresh_styles(false);
            for(const auto& child : el->m_children)
            {
                todo.push_back(child);
            }
        }
        if(m_master_css)
        {
            m_root->apply_stylesheet(*m_master_css);
        }
        if(m_mode == quirks_mode)
        {
            m_root->apply_stylesheet(pre_parsed_quirks_css());
        }
        const size_t sheets = m_css.size(); // <style> et <link> se reenregistrent : on enleve les doublons
        m_root->parse_attributes();
        m_css.resize(sheets);
        m_root->apply_stylesheet(m_styles);
        if(m_user_css)
        {
            m_root->apply_stylesheet(*m_user_css);
        }
        m_root->compute_styles();
        resolve_generated_quotes();
        rebuild_render_tree();
    }
} // namespace litehtml
]==])
endif()

# wwwiiu : donne acces aux attributs d'une balise (pour innerHTML / outerHTML en JavaScript)
file(READ "${litehtml_SOURCE_DIR}/include/litehtml/element.h" element_h)
if(NOT element_h MATCHES "html_attributes")
    string(REGEX REPLACE "(virtual std::string[ \t]+dump_get_name\\(\\);)"
        "virtual const attributes_list* html_attributes() const { return nullptr; }\n        \\1" element_h "${element_h}")
    file(WRITE "${litehtml_SOURCE_DIR}/include/litehtml/element.h" "${element_h}")
    file(READ "${litehtml_SOURCE_DIR}/include/litehtml/html_tag.h" tag_h)
    string(REPLACE "using ptr = std::shared_ptr<html_tag>;"
        "using ptr = std::shared_ptr<html_tag>;\n        const attributes_list* html_attributes() const override { return &m_attrs; }" tag_h "${tag_h}")
    file(WRITE "${litehtml_SOURCE_DIR}/include/litehtml/html_tag.h" "${tag_h}")
endif()

# wwwiiu : restyle() repasse par parse_attributes, qui ajoutait le texte des <option> a celui d'avant
file(READ "${litehtml_SOURCE_DIR}/src/el_option.cpp" option_cpp)
if(NOT option_cpp MATCHES "m_label.clear")
    string(REPLACE "get_text(m_label);" "m_label.clear();\n        get_text(m_label);" option_cpp "${option_cpp}")
    file(WRITE "${litehtml_SOURCE_DIR}/src/el_option.cpp" "${option_cpp}")
endif()
