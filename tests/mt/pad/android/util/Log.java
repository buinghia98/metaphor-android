package android.util;
public class Log { public static int e(String tag,String message,Throwable error) { System.out.println(tag+": "+message+": "+error); return 0; } }
