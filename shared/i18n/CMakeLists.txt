giraffa_add_module(i18n
    SOURCES
        src/translator.cxx
    DEPENDS
        Giraffa::protocol
        Boost::locale
)
