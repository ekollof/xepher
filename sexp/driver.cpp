#include <cctype>
#include <sstream>
#include <cassert>
#include <exception>

#include "driver.hh"
#include "xmpp/node.hh"
#include "strophe_compat.hh"

#include <FlexLexer.h>

// The flex C++ skeleton needs an input routine that flex only defines in
// libflpic's FlexLexer.cc, which we do not link (and some distros don't
// ship). Provide it here, mirroring FlexLexer.cc. Weak so a strong
// definition from libflpic wins if one is ever linked.
// flex >= 2.6.5 headers declare yyread(char *, size_t) (and define
// YY_FLEXLEXER_MAJOR_VERSION); flex 2.6.4 instead calls the protected
// virtual LexerInput(char *, int) and its header declares no yyread.
#if defined(YY_FLEXLEXER_MAJOR_VERSION)
#if defined(__clang__) || defined(__GNUC__)
__attribute__((weak))
#endif
int yyFlexLexer::yyread(char *buf, size_t max_size)
{
    if (yyin.eof() || yyin.fail())
        return 0;
    yyin.read(buf, static_cast<std::streamsize>(max_size));
    if (yyin.bad())
        return -1;
    return static_cast<int>(yyin.gcount());
}
#else
#if defined(__clang__) || defined(__GNUC__)
__attribute__((weak))
#endif
int yyFlexLexer::LexerInput(char *buf, int max_size)
{
    if (yyin.eof() || yyin.fail())
        return 0;
    yyin.read(buf, static_cast<std::streamsize>(max_size));
    if (yyin.bad())
        return -1;
    return static_cast<int>(yyin.gcount());
}
#endif

sexp::driver::~driver()
{
    delete(scanner);
    scanner = nullptr;
    delete(parser);
    parser = nullptr;
}

bool sexp::driver::parse(const char *text, std::ostream *debug = nullptr)
{
    assert(text != nullptr);
    std::istringstream stream{std::string(text)};
    return parse(stream, debug);
}

bool sexp::driver::parse(std::istream &stream, std::ostream *debug = nullptr)
{
    if(!stream.good() && stream.eof())
    {
        return false;
    }
    return parse_helper(stream, debug);
}


bool sexp::driver::parse_helper(std::istream &stream, std::ostream *debug)
{
    delete(scanner);
    try
    {
        scanner = new sexp::scanner(&stream);
    }
    catch(std::bad_alloc &ba)
    {
        throw std::runtime_error("Failed to allocate scanner");
    }

    delete(parser);
    try
    {
        parser = new sexp::parser((*scanner) /* scanner */,
                                  (*this) /* driver */);
    }
    catch(std::bad_alloc &ba)
    {
        throw std::runtime_error("Failed to allocate parser");
    }

    const int accept = 0;
    if (debug)
    {
        parser->set_debug_level(1);
        parser->set_debug_stream(*debug);
    }
    return parser->parse() == accept;
}

void sexp::driver::start_tag(const std::string &name)
{
    auto *stanza = stanza_new_named(context, name.data());
    stack.push_back(stanza);
}

void sexp::driver::end_tag()
{
    auto *stanza = stack.back();
    stack.pop_back();
    if (stack.empty())
        elements.push_back(stanza);
    else
        xepher::strophe::add_child_ex(stack.back(), stanza, false);
}

void sexp::driver::add_text(const std::string &text)
{
    auto *stanza = stanza_new_text(context, text.substr(1,text.length()-2).data());
    xepher::strophe::add_child_ex(stack.back(), stanza, false);
}

void sexp::driver::add_attr(const std::string &name, const std::string &value)
{
    xmpp_stanza_set_attribute(stack.back(), name.data(),
            value.substr(1,value.length()-2).data());
}
