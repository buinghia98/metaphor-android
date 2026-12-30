// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Just enough JSON for the guide's files, without Android's classes (the guide's logic is tested on the computer).
 *  Objects are LinkedHashMap, arrays ArrayList, numbers Double. */
final class GuideJson {
    private final String s;
    private int at;
    private GuideJson(String s) { this.s=s; }

    /** null for text that is not one JSON value. */
    static Object parse(String text) {
        try {
            GuideJson p=new GuideJson(text.startsWith("\ufeff") ? text.substring(1) : text);
            Object v=p.value(0);
            p.space();
            return p.at==p.s.length() ? v : null;
        } catch (RuntimeException e) { return null; }
    }
    private void space() { while (at<s.length() && s.charAt(at)<=' ') ++at; }
    private boolean take(char c) { space(); if (at<s.length() && s.charAt(at)==c) { ++at; return true; } return false; }
    private void want(char c) { if (!take(c)) throw new IllegalStateException(); }
    private Object value(int depth) {
        if (depth>32) throw new IllegalStateException();
        space();
        char c=s.charAt(at);
        if (c=='{') {
            ++at;
            Map<String,Object> m=new LinkedHashMap<>();
            if (take('}')) return m;
            do { space(); String k=string(); want(':'); m.put(k,value(depth+1)); } while (take(','));
            want('}');
            return m;
        }
        if (c=='[') {
            ++at;
            List<Object> l=new ArrayList<>();
            if (take(']')) return l;
            do l.add(value(depth+1)); while (take(','));
            want(']');
            return l;
        }
        if (c=='"') return string();
        if (s.startsWith("true",at)) { at+=4; return Boolean.TRUE; }
        if (s.startsWith("false",at)) { at+=5; return Boolean.FALSE; }
        if (s.startsWith("null",at)) { at+=4; return null; }
        int from=at;
        while (at<s.length() && "+-.eE0123456789".indexOf(s.charAt(at))>=0) ++at;
        return Double.valueOf(s.substring(from,at));
    }
    private String string() {
        if (s.charAt(at++)!='"') throw new IllegalStateException();
        StringBuilder b=new StringBuilder();
        for (;;) {
            char c=s.charAt(at++);
            if (c=='"') return b.toString();
            if (c!='\\') { b.append(c); continue; }
            c=s.charAt(at++);
            if (c=='u') { b.append((char)Integer.parseInt(s.substring(at,at+4),16)); at+=4; }
            else b.append(c=='n' ? '\n' : c=='t' ? '\t' : c=='r' ? '\r' : c=='b' ? '\b' : c=='f' ? '\f' : c);
        }
    }

    static String write(Object v) { StringBuilder b=new StringBuilder(); write(b,v); return b.toString(); }
    private static void write(StringBuilder b,Object v) {
        if (v instanceof Map) {
            b.append('{'); String sep="";
            for (Map.Entry<?,?> e:((Map<?,?>)v).entrySet()) { b.append(sep); sep=","; write(b,String.valueOf(e.getKey())); b.append(':'); write(b,e.getValue()); }
            b.append('}');
        } else if (v instanceof List) {
            b.append('['); String sep="";
            for (Object e:(List<?>)v) { b.append(sep); sep=","; write(b,e); }
            b.append(']');
        } else if (v instanceof String) {
            b.append('"');
            for (char c:((String)v).toCharArray()) {
                if (c=='"' || c=='\\') b.append('\\').append(c);
                else if (c<' ') b.append(String.format("\\u%04x",(int)c));
                else b.append(c);
            }
            b.append('"');
        } else b.append(v);
    }

    static Map<?,?> map(Object o) { return o instanceof Map ? (Map<?,?>)o : null; }
    static List<?> list(Object o) { return o instanceof List ? (List<?>)o : java.util.Collections.emptyList(); }
    static String text(Object o) { return o instanceof String ? (String)o : ""; }
    static int number(Object o,int missing) { return o instanceof Double ? ((Double)o).intValue() : missing; }
}
