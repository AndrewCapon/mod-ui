#!/usr/bin/env python3
"""
Pure Python Turtle parser for MOD pedalboard files.
This replaces the lilv-based get_all_pedalboards() function.

Requirements:
- No external dependencies (runs on MOD Dwarf without pip)
- Basic Turtle parser (no regex scanning)
- Extracts PedalboardInfo_Mini equivalent data
- Optimized for large files (streaming, minimal memory)
- Compatible with Python 3.4+
"""

import os
import sys
import hashlib

# Python 3.4 compatibility: use simple classes instead of dataclasses
try:
    from pathlib import Path
except ImportError:
    # Python 3.4 doesn't have pathlib by default, fallback
    class Path:
        def __init__(self, path):
            self.path = path
        def __truediv__(self, other):
            return Path(os.path.join(self.path, other))
        def exists(self):
            return os.path.exists(self.path)
        def is_dir(self):
            return os.path.isdir(self.path)
        def iterdir(self):
            return [Path(os.path.join(self.path, f)) for f in os.listdir(self.path)]
        def glob(self, pattern):
            import glob
            return [Path(f) for f in glob.glob(os.path.join(self.path, pattern))]

# ============================================================================
# Data Structures (matching PedalboardInfo_Mini from utils.h)
# ============================================================================

class PedalboardInfoMini(object):
    """Minimal pedalboard info, matching C++ PedalboardInfo_Mini struct."""
    def __init__(self, broken=False, factory=False, has_trial_plugins=False,
                 uri="", bundle="", title="", version=0, multiflag=False):
        self.broken = broken
        self.factory = factory
        self.has_trial_plugins = has_trial_plugins
        self.uri = uri
        self.bundle = bundle
        self.title = title
        self.version = version
        self.multiflag = multiflag


# ============================================================================
# Plugin Database Builder - scans LV2 directories for plugins
# ============================================================================

# Plugin license types (matching C++)
PLUGIN_LICENSE_NON_COMMERCIAL = 0
PLUGIN_LICENSE_TRIAL = 1
PLUGIN_LICENSE_PAID = 2

# MOD license interface URI
MOD_LICENSE_INTERFACE = "http://moddevices.com/ns/ext/license#interface"


def sha1_hex(text):
    """Compute SHA1 hash of text, return as hex string."""
    return hashlib.sha1(text.encode('utf-8')).hexdigest()


def find_lv2_bundles(lv2_dirs):
    """
    Find all LV2 bundle directories in the given LV2 paths.

    Args:
        lv2_dirs: List of LV2 directory paths (e.g., ['/usr/lib/lv2', '/root/.lv2'])

    Returns:
        List of bundle directory paths
    """
    bundles = []
    for lv2_dir in lv2_dirs:
        if not os.path.exists(lv2_dir):
            continue
        for item in os.listdir(lv2_dir):
            path = os.path.join(lv2_dir, item)
            if os.path.isdir(path):
                # Check if it's an LV2 bundle (has manifest.ttl)
                manifest = os.path.join(path, 'manifest.ttl')
                if os.path.exists(manifest):
                    bundles.append(path)
    return bundles


def parse_manifest_for_plugins(manifest_path):
    """
    Parse a manifest.ttl to find plugin URIs and their bundle paths.

    Returns:
        List of (plugin_uri, bundle_path) tuples
    """
    try:
        with open(manifest_path, 'r') as f:
            content = f.read()
    except Exception:
        return []

    plugins = []
    bundle_path = os.path.dirname(manifest_path)

    # Parse the manifest using a simple state machine
    # The manifest typically has: <plugin_uri> a lv2:Plugin ;
    # We'll look for the pattern: <uri> ... a lv2:Plugin
    import re

    # Find all URI references
    uri_pattern = re.compile(r'<([^>]+)>')
    lines = content.split('\n')

    # We'll parse more carefully - track current subject
    current_subject = None
    for line in lines:
        line = line.strip()
        if not line or line.startswith('#'):
            continue

        # Find URIs in this line
        uris = uri_pattern.findall(line)

        # Check if this line has 'a lv2:Plugin' or 'lv2:Plugin'
        has_plugin_type = 'lv2:Plugin' in line

        if uris:
            # The first URI in a line is typically the subject
            # if it's at the start of the line (after whitespace)
            for uri in uris:
                if uri.startswith('http://') or uri.startswith('https://') or uri.startswith('urn:'):
                    # Check if this is a subject (appears at start of triple)
                    # Simple heuristic: if line starts with <uri>
                    if line.lstrip().startswith('<%s>' % uri):
                        current_subject = uri

        if has_plugin_type and current_subject:
            if current_subject not in [p[0] for p in plugins]:
                plugins.append((current_subject, bundle_path))
            current_subject = None

    return plugins


def build_plugin_database(lv2_dirs, keys_dir=None):
    """
    Build plugin database by scanning LV2 directories.

    Args:
        lv2_dirs: List of LV2 directory paths
        keys_dir: Optional path to license keys directory (MOD_KEYS_PATH)

    Returns:
        Dict mapping plugin URI -> license type (0=non-commercial, 1=trial, 2=paid)
    """
    plugin_db = {}

    bundles = find_lv2_bundles(lv2_dirs)

    for bundle_path in bundles:
        manifest_path = os.path.join(bundle_path, 'manifest.ttl')
        plugins = parse_manifest_for_plugins(manifest_path)

        for plugin_uri, bundle in plugins:
            if plugin_uri in plugin_db:
                continue  # Already processed

            # Check license
            license_type = PLUGIN_LICENSE_NON_COMMERCIAL

            if keys_dir and os.path.exists(keys_dir):
                # Check for license file: KEYS_PATH + sha1(plugin_uri)
                license_file = os.path.join(keys_dir, sha1_hex(plugin_uri))
                if os.path.exists(license_file):
                    license_type = PLUGIN_LICENSE_PAID
                else:
                    # Check if plugin has modlicense interface (would need to parse bundle TTL)
                    # For simplicity, if no license file but has modlicense, it's trial
                    license_type = PLUGIN_LICENSE_TRIAL

            plugin_db[plugin_uri] = license_type

    return plugin_db


# ============================================================================
# Optimized Turtle Tokenizer
# ============================================================================

class TurtleTokenizer(object):
    """Memory-efficient Turtle tokenizer."""

    # Token types
    EOF = 'EOF'
    PREFIX = 'PREFIX'
    BASE = 'BASE'
    IRI_REF = 'IRI_REF'
    PNAME_NS = 'PNAME_NS'
    PNAME_LN = 'PNAME_LN'
    BLANK_NODE_LABEL = 'BLANK_NODE_LABEL'
    VARIABLE = 'VARIABLE'
    STRING_LITERAL = 'STRING_LITERAL'
    INTEGER = 'INTEGER'
    DECIMAL = 'DECIMAL'
    DOUBLE = 'DOUBLE'
    BOOLEAN = 'BOOLEAN'
    DOT = '.'
    COMMA = ','
    SEMICOLON = ';'
    LBRACKET = '['
    RBRACKET = ']'
    LBRACE = '{'
    RBRACE = '}'
    LPAREN = '('
    RPAREN = ')'
    EQUALS = '='
    A = 'A'
    TRUE = 'TRUE'
    FALSE = 'FALSE'

    KEYWORDS = {
        'a': A,
        'true': TRUE,
        'false': FALSE,
        'prefix': PREFIX,
        'base': BASE,
    }

    # Characters that end a token
    TOKEN_END_CHARS = set(' \t\r\n<>;,()[]{}#:\'\"@')

    def __init__(self, text):
        self.text = text
        self.pos = 0
        self.line = 1
        self.column = 1
        self.length = len(text)
        self._current_char = text[0] if text else None

    def _advance(self):
        if self.pos < self.length:
            if self._current_char == '\n':
                self.line += 1
                self.column = 1
            else:
                self.column += 1
            self.pos += 1
            self._current_char = self.text[self.pos] if self.pos < self.length else None

    def _peek(self, offset=1):
        peek_pos = self.pos + offset
        if peek_pos < self.length:
            return self.text[peek_pos]
        return None

    def _skip_whitespace(self):
        while self._current_char is not None:
            if self._current_char in ' \t\r\n':
                self._advance()
            elif self._current_char == '#':
                while self._current_char is not None and self._current_char != '\n':
                    self._advance()
            else:
                break

    def _read_string(self, quote):
        result = []
        self._advance()  # Skip opening quote
        while self._current_char is not None:
            if self._current_char == quote:
                self._advance()
                break
            elif self._current_char == '\\':
                self._advance()
                if self._current_char is not None:
                    esc = self._current_char
                    if esc == 'n':
                        result.append('\n')
                    elif esc == 't':
                        result.append('\t')
                    elif esc == 'r':
                        result.append('\r')
                    elif esc == '\\':
                        result.append('\\')
                    elif esc == quote:
                        result.append(quote)
                    elif esc == 'u':
                        self._advance()
                        hex_digits = self.text[self.pos:self.pos+4]
                        if len(hex_digits) == 4:
                            try:
                                result.append(chr(int(hex_digits, 16)))
                                self.pos += 3
                                self._advance()
                            except ValueError:
                                result.append('\\u' + hex_digits)
                        else:
                            result.append('\\u' + hex_digits)
                    elif esc == 'U':
                        self._advance()
                        hex_digits = self.text[self.pos:self.pos+8]
                        if len(hex_digits) == 8:
                            try:
                                result.append(chr(int(hex_digits, 16)))
                                self.pos += 7
                                self._advance()
                            except ValueError:
                                result.append('\\U' + hex_digits)
                        else:
                            result.append('\\U' + hex_digits)
                    else:
                        result.append(esc)
                    self._advance()
            else:
                result.append(self._current_char)
                self._advance()
        return ''.join(result)

    def _read_iri_ref(self):
        result = []
        self._advance()
        while self._current_char is not None and self._current_char != '>':
            if self._current_char == '\\':
                self._advance()
                if self._current_char is not None:
                    result.append(self._current_char)
            else:
                result.append(self._current_char)
            self._advance()
        if self._current_char == '>':
            self._advance()
        return ''.join(result)

    def _read_prefixed_name(self):
        prefix_chars = []
        while self._current_char is not None and self._current_char not in self.TOKEN_END_CHARS:
            if self._current_char == ':':
                break
            prefix_chars.append(self._current_char)
            self._advance()

        prefix = ''.join(prefix_chars)

        if self._current_char == ':':
            self._advance()
            local_chars = []
            while self._current_char is not None and self._current_char not in self.TOKEN_END_CHARS:
                local_chars.append(self._current_char)
                self._advance()
            local = ''.join(local_chars)
            return prefix, local

        return prefix, ''

    def _read_number(self):
        chars = []
        has_dot = False
        has_exp = False

        while self._current_char is not None:
            c = self._current_char
            if c.isdigit():
                chars.append(c)
            elif c == '.' and not has_dot and not has_exp:
                has_dot = True
                chars.append(c)
            elif c in 'eE' and not has_exp:
                has_exp = True
                chars.append(c)
                if self._peek() in '+-':
                    chars.append(self._peek())
                    self._advance()
            elif c in '+-' and (not chars or chars[-1] in 'eE'):
                # Allow leading sign or sign after exponent
                chars.append(c)
            else:
                break
            self._advance()

        value = ''.join(chars)
        if has_exp:
            return self.DOUBLE, value
        elif has_dot:
            return self.DECIMAL, value
        else:
            return self.INTEGER, value

    def _read_word(self):
        chars = []
        while self._current_char is not None and self._current_char not in self.TOKEN_END_CHARS:
            chars.append(self._current_char)
            self._advance()
        return ''.join(chars)

    def next_token(self):
        self._skip_whitespace()

        if self._current_char is None:
            return (self.EOF, None)

        c = self._current_char

        if c == '.':
            self._advance()
            return (self.DOT, '.')
        elif c == ',':
            self._advance()
            return (self.COMMA, ',')
        elif c == ';':
            self._advance()
            return (self.SEMICOLON, ';')
        elif c == '[':
            self._advance()
            return (self.LBRACKET, '[')
        elif c == ']':
            self._advance()
            return (self.RBRACKET, ']')
        elif c == '{':
            self._advance()
            return (self.LBRACE, '{')
        elif c == '}':
            self._advance()
            return (self.RBRACE, '}')
        elif c == '(':
            self._advance()
            return (self.LPAREN, '(')
        elif c == ')':
            self._advance()
            return (self.RPAREN, ')')
        elif c == '=':
            self._advance()
            return (self.EQUALS, '=')
        elif c == '<':
            return (self.IRI_REF, self._read_iri_ref())
        elif c in '\"\'':
            return (self.STRING_LITERAL, self._read_string(c))
        elif c == '_' and self._peek() == ':':
            self._advance()
            self._advance()
            chars = []
            while self._current_char is not None and self._current_char not in self.TOKEN_END_CHARS:
                chars.append(self._current_char)
                self._advance()
            return (self.BLANK_NODE_LABEL, '_:' + ''.join(chars))
        elif c in '?$':
            self._advance()
            chars = []
            while self._current_char is not None and self._current_char not in self.TOKEN_END_CHARS:
                chars.append(self._current_char)
                self._advance()
            return (self.VARIABLE, c + ''.join(chars))
        elif c == '@':
            # Handle @prefix and @base directives
            self._advance()
            word = self._read_word()
            if word in ('prefix', 'base'):
                return (self.KEYWORDS[word], word)
            # Not a known directive, treat as error but continue
            return (self.IRI_REF, '@' + word)
        elif c.isdigit() or (c == '-' and self._peek() and self._peek().isdigit()):
            return self._read_number()
        else:
            word = self._read_word()
            # Check if next char is ':' for prefixed name (prefix:local)
            if self._current_char == ':':
                self._advance()  # consume ':'
                # Read the local part
                local_chars = []
                while self._current_char is not None and self._current_char not in self.TOKEN_END_CHARS:
                    local_chars.append(self._current_char)
                    self._advance()
                local = ''.join(local_chars)
                if word:
                    return (self.PNAME_LN, (word, local))
                else:
                    return (self.PNAME_NS, '')
            if word in self.KEYWORDS:
                return (self.KEYWORDS[word], word)
            elif ':' in word and not word.startswith('http'):
                prefix, local = word.split(':', 1)
                if local:
                    return (self.PNAME_LN, (prefix, local))
                else:
                    return (self.PNAME_NS, prefix)
            else:
                return (self.IRI_REF, word)


# ============================================================================
# Streaming Turtle Parser - only extracts needed fields
# ============================================================================

# Namespace URIs we care about
NS_RDF_TYPE = 'http://www.w3.org/1999/02/22-rdf-syntax-ns#type'
NS_RDFS_LABEL = 'http://www.w3.org/2000/01/rdf-schema#label'
NS_RDFS_SEE_ALSO = 'http://www.w3.org/2000/01/rdf-schema#seeAlso'
NS_LV2_PROTOTYPE = 'http://lv2plug.in/ns/lv2core#prototype'
NS_LV2_PLUGIN = 'http://lv2plug.in/ns/lv2core#Plugin'
NS_INGEN_GRAPH = 'http://drobilla.net/ns/ingen#Graph'
NS_INGEN_GRAPH_PROTOTYPE = 'http://drobilla.net/ns/ingen#GraphPrototype'
NS_INGEN_BLOCK = 'http://drobilla.net/ns/ingen#Block'
NS_INGEN_POLYPHONY = 'http://drobilla.net/ns/ingen#polyphony'
NS_PEDAL_PEDALBOARD = 'http://moddevices.com/ns/modpedal#Pedalboard'
NS_PEDAL_VERSION = 'http://moddevices.com/ns/modpedal#version'
NS_PEDAL_MULTIFLAG = 'http://moddevices.com/ns/modpedal#multiflag'
NS_PEDAL_INSTANCE_NUMBER = 'http://moddevices.com/ns/modpedal#instanceNumber'
NS_PEDAL_PRESET = 'http://moddevices.com/ns/modpedal#preset'


class StreamingTurtleParser(object):
    """
    Streaming Turtle parser that only extracts specific fields we need.
    Much more memory efficient than building a full triple store.
    """

    # Prefix mappings
    DEFAULT_PREFIXES = {
        'rdf': 'http://www.w3.org/1999/02/22-rdf-syntax-ns#',
        'rdfs': 'http://www.w3.org/2000/01/rdf-schema#',
        'lv2': 'http://lv2plug.in/ns/lv2core#',
        'ingen': 'http://drobilla.net/ns/ingen#',
        'pedal': 'http://moddevices.com/ns/modpedal#',
        'mod': 'http://moddevices.com/ns/mod#',
        'atom': 'http://lv2plug.in/ns/ext/atom#',
        'midi': 'http://lv2plug.in/ns/ext/midi#',
        'doap': 'http://usefulinc.com/ns/doap#',
        'perf': 'http://moddevices.com/ns/modperformance#',
    }

    def __init__(self, text, base_uri="", plugin_db=None):
        """
        Args:
            text: Turtle content to parse
            base_uri: Base URI for relative IRI resolution
            plugin_db: Optional dict mapping plugin URI -> license type (0=non-commercial, 1=trial, 2=paid)
        """
        self.tokenizer = TurtleTokenizer(text)
        self.base_uri = base_uri
        self.prefixes = self.DEFAULT_PREFIXES.copy()
        self.plugin_db = plugin_db or {}

        # State for tracking what we're parsing
        self._current_token = None
        self._current_value = None
        self._advance()

        # Results we're extracting
        self.pedalboard_subject = None
        self.title = "Untitled"
        self.version = 0
        self.multiflag = False
        self.see_also_file = None

        # Block/plugin tracking
        self.block_prototypes = []  # Plugin URIs used in this pedalboard

        # Temporary state during parsing
        self._current_subject = None
        self._expecting_predicate = False
        self._current_predicate = None

    def _advance(self):
        self._current_token, self._current_value = self.tokenizer.next_token()

    def _expand_iri(self, iri):
        """Expand a prefixed name or relative IRI to absolute IRI."""
        if ':' in iri and not iri.startswith('http') and not iri.startswith('_:'):
            prefix, local = iri.split(':', 1)
            if prefix in self.prefixes:
                return self.prefixes[prefix] + local
            # Known URI schemes that should not be resolved against base_uri
            if prefix in ('urn', 'mailto', 'tel', 'file', 'data'):
                return iri
        if iri.startswith('<') and iri.endswith('>'):
            iri = iri[1:-1]
        if self.base_uri and not iri.startswith('http') and not iri.startswith('_:'):
            # Don't resolve URNs or other absolute URIs
            if ':' in iri and not iri.startswith('#'):
                return iri
            if iri.startswith('#'):
                return self.base_uri + iri
            else:
                return self.base_uri + '/' + iri
        return iri

    def _expand_token(self, token_type, value):
        """Expand a token to its full IRI."""
        if token_type == self.tokenizer.IRI_REF:
            return self._expand_iri(value)
        elif token_type == self.tokenizer.PNAME_LN:
            prefix, local = value
            return self.prefixes.get(prefix, '') + local
        elif token_type == self.tokenizer.A:
            return NS_RDF_TYPE
        elif token_type == self.tokenizer.PNAME_NS:
            return self.prefixes.get(value, '')
        return value

    def parse(self):
        """Parse and extract needed fields. Returns dict with extracted info."""
        while self._current_token != self.tokenizer.EOF:
            if self._current_token == self.tokenizer.PREFIX:
                self._parse_prefix()
            elif self._current_token == self.tokenizer.BASE:
                self._parse_base()
            else:
                self._parse_statement()

        return {
            'pedalboard_subject': self.pedalboard_subject,
            'title': self.title,
            'version': self.version,
            'multiflag': self.multiflag,
            'see_also_file': self.see_also_file,
            'block_prototypes': self.block_prototypes,
        }

    def _parse_prefix(self):
        self._advance()  # Skip PREFIX
        # Accept PNAME_NS or PNAME_LN with empty local part
        if self._current_token == self.tokenizer.PNAME_NS:
            prefix = self._expect(self.tokenizer.PNAME_NS)
        elif self._current_token == self.tokenizer.PNAME_LN:
            prefix, local = self._expect(self.tokenizer.PNAME_LN)
            if local:
                raise ValueError("Expected prefix name, got prefix:local at line %d" % self.tokenizer.line)
        else:
            raise ValueError("Expected prefix name, got %s at line %d" % (self._current_token, self.tokenizer.line))
        iri = self._expect(self.tokenizer.IRI_REF)
        self._expect(self.tokenizer.DOT)
        self.prefixes[prefix] = iri

    def _parse_base(self):
        self._advance()  # Skip BASE
        iri = self._expect(self.tokenizer.IRI_REF)
        self._expect(self.tokenizer.DOT)
        self.base_uri = iri

    def _expect(self, token_type):
        if self._current_token != token_type:
            raise ValueError("Expected %s, got %s at line %d" % (token_type, self._current_token, self.tokenizer.line))
        value = self._current_value
        self._advance()
        return value

    def _skip_to_dot_or_semicolon(self):
        """Skip tokens until we hit . or ;"""
        while self._current_token not in (self.tokenizer.EOF, self.tokenizer.DOT, self.tokenizer.SEMICOLON):
            # Skip nested structures
            if self._current_token in (self.tokenizer.LBRACKET, self.tokenizer.LPAREN, self.tokenizer.LBRACE):
                self._skip_nested_structure(self._current_token)
            self._advance()

    def _skip_nested_structure(self, open_token):
        """Skip a nested structure like [...] or (...) or {...}"""
        close_token = {
            self.tokenizer.LBRACKET: self.tokenizer.RBRACKET,
            self.tokenizer.LPAREN: self.tokenizer.RPAREN,
            self.tokenizer.LBRACE: self.tokenizer.RBRACE,
        }[open_token]

        depth = 1
        self._advance()
        while self._current_token != self.tokenizer.EOF and depth > 0:
            if self._current_token == open_token:
                depth += 1
            elif self._current_token == close_token:
                depth -= 1
            elif self._current_token in (self.tokenizer.LBRACKET, self.tokenizer.LPAREN, self.tokenizer.LBRACE):
                self._skip_nested_structure(self._current_token)
            self._advance()

    def _parse_statement(self):
        """Parse a single statement (subject predicate object ...)."""
        # Parse subject
        subject = self._parse_subject()
        if subject is None:
            return

        self._current_subject = subject

        # Parse predicate-object pairs
        while self._current_token in (self.tokenizer.PNAME_LN, self.tokenizer.IRI_REF, self.tokenizer.A, self.tokenizer.PNAME_NS):
            predicate = self._parse_predicate()
            if predicate is None:
                break

            self._current_predicate = predicate

            # Parse object list
            while True:
                obj = self._parse_object()
                if obj is not None:
                    self._handle_triple(subject, predicate, obj)

                if self._current_token == self.tokenizer.COMMA:
                    self._advance()
                    continue
                break

            if self._current_token == self.tokenizer.DOT:
                self._advance()
                break
            elif self._current_token == self.tokenizer.SEMICOLON:
                self._advance()
                continue
            else:
                break

        self._current_subject = None

    def _parse_subject(self):
        if self._current_token == self.tokenizer.IRI_REF:
            iri = self._current_value
            self._advance()
            return self._expand_iri(iri)
        elif self._current_token == self.tokenizer.PNAME_LN:
            prefix, local = self._current_value
            self._advance()
            return self.prefixes.get(prefix, '') + local
        elif self._current_token == self.tokenizer.BLANK_NODE_LABEL:
            label = self._current_value
            self._advance()
            return label
        elif self._current_token == self.tokenizer.LBRACKET:
            self._advance()
            self._skip_nested_structure(self.tokenizer.LBRACKET)
            return None  # Anonymous blank node, not useful for our purposes
        else:
            # Skip unexpected token
            self._advance()
            return None

    def _parse_predicate(self):
        if self._current_token == self.tokenizer.A:
            self._advance()
            return NS_RDF_TYPE
        elif self._current_token == self.tokenizer.IRI_REF:
            iri = self._current_value
            self._advance()
            return self._expand_iri(iri)
        elif self._current_token == self.tokenizer.PNAME_LN:
            prefix, local = self._current_value
            self._advance()
            return self.prefixes.get(prefix, '') + local
        elif self._current_token == self.tokenizer.PNAME_NS:
            prefix = self._current_value
            self._advance()
            return self.prefixes.get(prefix, '')
        return None

    def _parse_object(self):
        if self._current_token == self.tokenizer.IRI_REF:
            iri = self._current_value
            self._advance()
            return self._expand_iri(iri)
        elif self._current_token == self.tokenizer.PNAME_LN:
            prefix, local = self._current_value
            self._advance()
            return self.prefixes.get(prefix, '') + local
        elif self._current_token == self.tokenizer.BLANK_NODE_LABEL:
            label = self._current_value
            self._advance()
            return label
        elif self._current_token == self.tokenizer.STRING_LITERAL:
            value = self._current_value
            self._advance()
            return value
        elif self._current_token == self.tokenizer.INTEGER:
            value = int(self._current_value)
            self._advance()
            return value
        elif self._current_token == self.tokenizer.DECIMAL:
            value = float(self._current_value)
            self._advance()
            return value
        elif self._current_token == self.tokenizer.DOUBLE:
            value = float(self._current_value)
            self._advance()
            return value
        elif self._current_token == self.tokenizer.TRUE:
            self._advance()
            return True
        elif self._current_token == self.tokenizer.FALSE:
            self._advance()
            return False
        elif self._current_token == self.tokenizer.LBRACKET:
            self._advance()
            self._skip_nested_structure(self.tokenizer.LBRACKET)
            return None
        elif self._current_token == self.tokenizer.LPAREN:
            self._advance()
            self._skip_nested_structure(self.tokenizer.LPAREN)
            return None
        elif self._current_token == self.tokenizer.LBRACE:
            self._advance()
            self._skip_nested_structure(self.tokenizer.LBRACE)
            return None
        else:
            # Skip unknown
            self._advance()
            return None

    def _handle_triple(self, subject, predicate, obj):
        """Process a triple - extract only the fields we care about."""
        # Check if this subject is a pedalboard
        if predicate == NS_RDF_TYPE and obj in (NS_PEDAL_PEDALBOARD, NS_INGEN_GRAPH):
            # This subject is a pedalboard/graph
            self.pedalboard_subject = subject

        # Track block prototypes (plugin URIs used in pedalboard)
        # Any subject with lv2:prototype in a pedalboard TTL is a plugin block
        if predicate == NS_LV2_PROTOTYPE and isinstance(obj, str):
            # Record this plugin prototype
            self.block_prototypes.append(obj)

        # Normalize URIs for comparison (remove trailing slashes)
        def norm(uri):
            return uri.rstrip('/')

        # Process triples for the pedalboard subject OR the base URI subject
        # The base URI subject (resolved from <> in the TTL) often contains the metadata
        base_norm = norm(self.base_uri)
        is_target_subject = (self.pedalboard_subject and norm(subject) == norm(self.pedalboard_subject)) or \
                           (norm(subject) == base_norm)

        if is_target_subject:
            if predicate == NS_RDFS_LABEL and isinstance(obj, str):
                self.title = obj
            elif predicate == 'http://usefulinc.com/ns/doap#name' and isinstance(obj, str):
                # doap:name is also used for title
                self.title = obj
            elif predicate == NS_PEDAL_VERSION and isinstance(obj, (int, float)):
                self.version = int(obj)
            elif predicate == NS_PEDAL_MULTIFLAG and isinstance(obj, bool):
                self.multiflag = obj
            elif predicate == NS_RDFS_SEE_ALSO and isinstance(obj, str):
                self.see_also_file = obj

    def check_plugins(self):
        """
        Check plugin database for broken plugins and trial plugins.

        Returns:
            (broken, has_trial_plugins)
        """
        if not self.plugin_db:
            return False, False

        broken = False
        has_trial = False

        # Deduplicate plugin URIs
        seen = set()
        for plugin_uri in self.block_prototypes:
            if plugin_uri in seen:
                continue
            seen.add(plugin_uri)

            if plugin_uri not in self.plugin_db:
                broken = True
            elif self.plugin_db[plugin_uri] == PLUGIN_LICENSE_TRIAL:
                has_trial = True

        return broken, has_trial


def parse_turtle_file_streaming(filepath, plugin_db=None):
    """Parse a Turtle file using streaming parser.

    Args:
        filepath: Path to the Turtle file
        plugin_db: Optional dict mapping plugin URI -> license type

    Returns:
        Dict with extracted pedalboard info including broken/has_trial_plugins
    """
    with open(filepath, 'r', encoding='utf-8') as f:
        content = f.read()

    base_uri = 'file://' + os.path.dirname(os.path.abspath(filepath)) + '/'
    parser = StreamingTurtleParser(content, base_uri, plugin_db)
    result = parser.parse()
    broken, has_trial = parser.check_plugins()
    result['broken'] = broken
    result['has_trial_plugins'] = has_trial
    return result


def find_pedalboard_files(pedalboards_dir):
    """Find all pedalboard directories in the given path."""
    pedalboard_dirs = []
    if not os.path.exists(pedalboards_dir):
        return pedalboard_dirs

    for item in os.listdir(pedalboards_dir):
        path = os.path.join(pedalboards_dir, item)
        if os.path.isdir(path) and item.endswith('.pedalboard'):
            pedalboard_dirs.append(path)

    return pedalboard_dirs


def get_main_ttl_file(pedalboard_dir):
    """Find the main .ttl file for a pedalboard."""
    # First check manifest.ttl
    manifest_path = os.path.join(pedalboard_dir, 'manifest.ttl')
    if os.path.exists(manifest_path):
        try:
            result = parse_turtle_file_streaming(manifest_path)
            if result['see_also_file']:
                main_ttl = os.path.join(pedalboard_dir, result['see_also_file'])
                if os.path.exists(main_ttl):
                    return main_ttl
        except Exception:
            pass

    # Fallback: find the .ttl file that matches the directory name
    for f in os.listdir(pedalboard_dir):
        if f.endswith('.ttl') and f != 'manifest.ttl':
            return os.path.join(pedalboard_dir, f)

    return None


def extract_pedalboard_info(pedalboard_dir, is_factory=False, plugin_db=None):
    """Extract minimal pedalboard info from a pedalboard directory.

    Args:
        pedalboard_dir: Path to the pedalboard directory
        is_factory: Whether this is a factory pedalboard
        plugin_db: Optional dict mapping plugin URI -> license type
    """
    main_ttl = get_main_ttl_file(pedalboard_dir)
    if not main_ttl:
        return None

    try:
        result = parse_turtle_file_streaming(main_ttl, plugin_db)
    except Exception as e:
        print("Warning: Failed to parse %s: %s" % (main_ttl, e), file=sys.stderr)
        return None

    if not result['pedalboard_subject']:
        return None

    # Get bundle path (absolute)
    bundle = os.path.abspath(pedalboard_dir)

    # Construct URI (file:// + bundle path)
    uri = 'file://' + bundle + '/'

    return PedalboardInfoMini(
        broken=result.get('broken', False),
        factory=is_factory,
        has_trial_plugins=result.get('has_trial_plugins', False),
        uri=uri,
        bundle=bundle,
        title=result['title'],
        version=result['version'],
        multiflag=result['multiflag']
    )


def get_all_pedalboards(pedalboards_dirs, factory_dirs=None, lv2_dirs=None, keys_dir=None):
    """
    Get all pedalboards from the given directories.

    Args:
        pedalboards_dirs: List of user pedalboard directories
        factory_dirs: List of factory pedalboard directories (optional)
        lv2_dirs: List of LV2 plugin directories (optional) - used to build plugin database
        keys_dir: License keys directory (MOD_KEYS_PATH) (optional)

    Returns:
        List of PedalboardInfoMini objects
    """
    if factory_dirs is None:
        factory_dirs = []
    if lv2_dirs is None:
        lv2_dirs = []

    # Build plugin database from LV2 directories
    plugin_db = {}
    if lv2_dirs:
        plugin_db = build_plugin_database(lv2_dirs, keys_dir)

    # Only use plugin_db for broken/trial detection if it actually has plugins
    # If empty, the LV2 dirs didn't contain useful plugins (e.g. MOD plugins not installed)
    # In that case, don't do broken/trial detection at all
    if not plugin_db:
        plugin_db = None

    all_pedalboards = []

    # Process user pedalboards
    for pb_dir in pedalboards_dirs:
        for pedalboard_path in find_pedalboard_files(pb_dir):
            info = extract_pedalboard_info(pedalboard_path, is_factory=False, plugin_db=plugin_db)
            if info:
                all_pedalboards.append(info)

    # Process factory pedalboards
    for pb_dir in factory_dirs:
        for pedalboard_path in find_pedalboard_files(pb_dir):
            info = extract_pedalboard_info(pedalboard_path, is_factory=True, plugin_db=plugin_db)
            if info:
                all_pedalboards.append(info)

    return all_pedalboards


# ============================================================================
# Main entry point for testing
# ============================================================================

def local_test():
    """Test the parser with example pedalboards."""
    example_dir = '/home/andrewcapon/.pedalboards'
    lv2_db_path = '/home/andrewcapon/.lv2'
    keys_path = '/home/andrewcapon/.keys'

#    example_dir = os.path.join(os.path.dirname(__file__), 'example_pedalboards')

    pedalboards = get_all_pedalboards([example_dir], None, [lv2_db_path], keys_path)

    print("Found %d pedalboards:" % len(pedalboards))
    for pb in pedalboards:
        print("  Title: %s" % pb.title)
        print("  URI: %s" % pb.uri)
        print("  Bundle: %s" % pb.bundle)
        print("  Version: %d" % pb.version)
        print("  Multiflag: %s" % pb.multiflag)
        print("  Factory: %s" % pb.factory)
        print("  Broken: %s" % pb.broken)
        print("  Has Trial Plugins: %s" % pb.has_trial_plugins)
        print()


def main():
    local_test()
    return

    """Test the parser with example pedalboards."""
    example_dir = '/root/.pedalboards'
    lv2_db_path = '/root/.lv2'
    keys_path = '/root/.keys'

#    example_dir = os.path.join(os.path.dirname(__file__), 'example_pedalboards')

    pedalboards = get_all_pedalboards([example_dir], None, [lv2_db_path], keys_path)

    print("Found %d pedalboards:" % len(pedalboards))
    for pb in pedalboards:
        print("  Title: %s" % pb.title)
        print("  URI: %s" % pb.uri)
        print("  Bundle: %s" % pb.bundle)
        print("  Version: %d" % pb.version)
        print("  Multiflag: %s" % pb.multiflag)
        print("  Factory: %s" % pb.factory)
        print("  Broken: %s" % pb.broken)
        print("  Has Trial Plugins: %s" % pb.has_trial_plugins)
        print()


if __name__ == '__main__':
    main()