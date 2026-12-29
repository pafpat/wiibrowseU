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
