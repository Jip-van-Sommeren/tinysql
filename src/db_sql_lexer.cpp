#include "db_sql_lexer.h"
#include "db_query_exception.h"

#include <cctype>
#include <stdexcept>
#include <utility>
#include <array>
#include <algorithm>

Lexer::Lexer(std::string input)
    : input(std::move(input)), pos(0) {}

std::vector<Token> Lexer::tokenize()
{
    std::vector<Token> tokens;

    while (!isAtEnd())
    {
        char c = peek();

        if (std::isspace(static_cast<unsigned char>(c)))
        {
            skipWhitespace();
        }
        else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_')
        {
            tokens.push_back(readWord());
        }
        else if (std::isdigit(static_cast<unsigned char>(c)))
        {
            tokens.push_back(readNumber());
        }
        else if (c == '\'')
        {
            tokens.push_back(readString());
        }
        else if (c == ',')
        {
            advance();
            tokens.push_back({TokenType::Comma, ","});
        }
        else if (c == ';')
        {
            advance();
            tokens.push_back({TokenType::Semicolon, ";"});
        }
        else if (c == '(')
        {
            advance();
            tokens.push_back({TokenType::LeftParen, "("});
        }
        else if (c == ')')
        {
            advance();
            tokens.push_back({TokenType::RightParen, ")"});
        }
        else if (c == '.')
        {
            advance();
            tokens.push_back({TokenType::Dot, "."});
        }
        else if (isOperatorStart(c))
        {
            tokens.push_back(readOperator());
        }
        else
        {
            throw QueryException(QueryErrorCode::Syntax, std::string("Unexpected character: ") + c);
        }
    }

    tokens.push_back({TokenType::End, ""});
    return tokens;
}

bool Lexer::isAtEnd() const
{
    return pos >= input.size();
}

char Lexer::peek() const
{
    return input[pos];
}

char Lexer::advance()
{
    return input[pos++];
}

void Lexer::skipWhitespace()
{
    while (!isAtEnd() && std::isspace(static_cast<unsigned char>(peek())))
    {
        advance();
    }
}

Token Lexer::readWord()
{
    std::size_t start = pos;

    while (!isAtEnd() &&
           (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_'))
    {
        advance();
    }

    std::string text = input.substr(start, pos - start);

    if (isKeyword(text))
    {
        return {TokenType::Keyword, text};
    }

    return {TokenType::Identifier, text};
}

Token Lexer::readNumber()
{
    std::size_t start = pos;

    while (!isAtEnd() && std::isdigit(static_cast<unsigned char>(peek())))
    {
        advance();
    }

    if (!isAtEnd() && peek() == '.')
    {
        advance();

        while (!isAtEnd() && std::isdigit(static_cast<unsigned char>(peek())))
        {
            advance();
        }
    }

    return {TokenType::Number, input.substr(start, pos - start)};
}

Token Lexer::readString()
{
    advance(); // consume opening '

    std::size_t start = pos;

    while (!isAtEnd() && peek() != '\'')
    {
        advance();
    }

    if (isAtEnd())
    {
        throw QueryException(QueryErrorCode::Syntax, "Unterminated string literal");
    }

    std::string text = input.substr(start, pos - start);

    advance(); // consume closing '

    return {TokenType::String, text};
}

Token Lexer::readOperator()
{
    char c = advance();

    if (!isAtEnd())
    {
        char next = peek();

        if ((c == '>' && next == '=') ||
            (c == '<' && next == '=') ||
            (c == '!' && next == '=') ||
            (c == '<' && next == '>'))
        {
            advance();
            return {TokenType::Operator, std::string{c} + next};
        }
    }

    return {TokenType::Operator, std::string{c}};
}

bool Lexer::isOperatorStart(char c) const
{
    static constexpr std::array<char, 8> operatorArray{'=', '>', '<', '!',
                                                       '+', '-', '*', '/'};
    return std::ranges::contains(operatorArray, c);
}

bool Lexer::isKeyword(const std::string &word) const
{
    static constexpr std::array<std::string_view, 58> keyWordArray{"SELECT",
                                                                   "AS",
                                                                   "FROM",
                                                                   "WHERE",
                                                                   "INSERT",
                                                                   "INTO",
                                                                   "VALUES",
                                                                   "UPDATE",
                                                                   "SET",
                                                                   "DELETE",
                                                                   "GROUP",
                                                                   "INDEX",
                                                                   "EXISTS",
                                                                   "IN",
                                                                   "BY",
                                                                   "ORDER",
                                                                   "ASC",
                                                                   "DESC",
                                                                   "NULLS",
                                                                   "LAST",
                                                                   "FIRST",
                                                                   "LIMIT",
                                                                   "OFFSET",
                                                                   "HAVING",
                                                                   "CREATE",
                                                                   "TABLE",
                                                                   "CONSTRAINT",
                                                                   "PRIMARY",
                                                                   "KEY",
                                                                   "FOREIGN",
                                                                   "REFERENCES",
                                                                   "UNIQUE",
                                                                   "DEFAULT",
                                                                   "CHECK",
                                                                   "NULL",
                                                                   "AND",
                                                                   "IS",
                                                                   "NOT",
                                                                   "ON",
                                                                   "INNER",
                                                                   "OUTER",
                                                                   "CROSS",
                                                                   "LEFT",
                                                                   "RIGHT",
                                                                   "FULL",
                                                                   "JOIN",
                                                                   "TRUE",
                                                                   "FALSE",
                                                                   "DROP",
                                                                   "CASCADE",
                                                                   "TRUNCATE",
                                                                   "ADD",
                                                                   "COLUMN",
                                                                   "ALTER",
                                                                   "RENAME",
                                                                   "TO",
                                                                   "OR",
                                                                   "DISTINCT"};

    return isDataTypeKeyword(word) || std::ranges::contains(keyWordArray, word);
}

bool Lexer::isDataTypeKeyword(const std::string &word) const
{
    static constexpr std::array<std::string_view, 13> dataTypeKeyWordArray{"INT",
                                                                           "SMALLINT",
                                                                           "VARCHAR",
                                                                           "TEXT",
                                                                           "DATE",
                                                                           "DOUBLE",
                                                                           "FLOAT",
                                                                           "DECIMAL",
                                                                           "NUMERIC",
                                                                           "BIGINT",
                                                                           "BOOLEAN",
                                                                           "DATETIME",
                                                                           "DATETIMEOFFSET"};
    return std::ranges::contains(dataTypeKeyWordArray, word);
}
