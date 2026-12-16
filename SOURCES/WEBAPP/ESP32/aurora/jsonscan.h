#ifndef JSONSCAN_H_
#define JSONSCAN_H_

#include <string.h>

/*! Finds where the values of a NUL-terminated JSON text begin and end, so that a large text can
 *  be parsed one value at a time. Takes the notations ArduinoJson 6.13 takes: strings in " or ',
 *  keys without quotes, // and block comments. It does not validate a value: that is left to
 *  the parser the value is given to. Each step returns false where the text ends too early or
 *  cannot be JSON. No dependencies.
 */
class JsonScan
{
public:
  explicit JsonScan( char* text ) : p_( text ) {}

  char* pos( void ) const { return p_; }

  /*! Skips spaces and comments; false at the end of the text. */
  bool space( void )
  {
    for( ;; )
    {
      if( *p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n' )
        p_++;
      else if( *p_ == '/' )
      {
        const bool block = ( p_[1] == '*' );
        if( !block && p_[1] != '/' )
          return false;
        char* end = strstr( p_ + 2, block ? "*/" : "\n" );
        if( !end )
          return false;
        p_ = end + ( block ? 2 : 1 );
      }
      else
        return *p_ != '\0';
    }
  }

  /*! Takes c if it is next. */
  bool take( char c )
  {
    if( *p_ != c )
      return false;
    p_++;
    return true;
  }

  /*! Skips one value, or an object's key. */
  bool value( void )
  {
    if( *p_ == '"' || *p_ == '\'' )
      return string();
    if( *p_ != '{' && *p_ != '[' )
      return word();
    int depth = 0;
    while( space() )
    {
      const char c = *p_;
      if( c == '"' || c == '\'' )
      {
        if( !string() )
          return false;
        continue;
      }
      p_++;
      if( c == '{' || c == '[' )
        depth++;
      else if( ( c == '}' || c == ']' ) && --depth == 0 )
        return true;
    }
    return false;
  }

  /*! True if the key from begin to end (as skipped by value()) reads name, a word without control
   *  characters. */
  static bool keyIs( const char* begin, const char* end, const char* name )
  {
    if( *begin == '"' || *begin == '\'' )
    {
      begin++;
      end--;
    }
    for( ; begin < end; begin++, name++ )
    {
      if( *begin == '\\' && strchr( "bfnrtu", *++begin ) )  // a control character; \u is no valid JSON to ArduinoJson
        return false;
      if( *begin != *name )
        return false;
    }
    return *name == '\0';
  }

private:
  bool string( void )
  {
    const char quote = *p_++;
    for( ; *p_ != quote; p_++ )
      if( *p_ == '\0' || ( *p_ == '\\' && *++p_ == '\0' ) )
        return false;
    p_++;
    return true;
  }

  bool word( void )
  {
    const char* begin = p_;
    while( ( *p_ >= '0' && *p_ <= '9' ) || ( *p_ >= 'A' && *p_ <= 'Z' ) || ( *p_ >= '_' && *p_ <= 'z' )
           || *p_ == '+' || *p_ == '-' || *p_ == '.' )
      p_++;
    return p_ > begin;
  }

  char* p_;
};

#endif
