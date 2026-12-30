// SPDX-License-Identifier: GPL-3.0-or-later
package com.ducvd89.metaphor;

import android.content.Context;
import android.net.ConnectivityManager;
import com.ducvd89.metaphor.UpdateProblem.Why;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLException;

/** The updater's connection: https only, no redirect followed by itself, no key, and nothing about the player or the device
 *  in a request (Android's own User-Agent would name the device). */
final class UpdateNet implements UpdateDownload.Web {
    private static final int CONNECT_MS=15000, READ_MS=20000, MOST=8<<20;
    private static final String AGENT="metaphor-android-updater";

    private static HttpsURLConnection open(String url,String accept) throws IOException {
        URL u=new URL(url);
        if (!u.getProtocol().equals("https")) throw new IOException("not https");
        HttpsURLConnection c=(HttpsURLConnection)u.openConnection();
        c.setInstanceFollowRedirects(false);
        c.setConnectTimeout(CONNECT_MS); c.setReadTimeout(READ_MS);
        c.setUseCaches(false);
        c.setRequestProperty("User-Agent",AGENT);
        c.setRequestProperty("Accept",accept);
        return c;
    }
    private static UpdateProblem problem(IOException e) {
        return e instanceof UpdateProblem ? (UpdateProblem)e : new UpdateProblem(e instanceof SocketTimeoutException ? Why.SLOW : e instanceof SSLException ? Why.SECURE
            : e instanceof UnknownHostException || e instanceof java.net.SocketException ? Why.OFFLINE : Why.SLOW,e.getClass().getSimpleName());
    }

    /** GitHub's list of the repository's releases. */
    static String releases(String repo) throws UpdateProblem {
        HttpsURLConnection c=null;
        try {
            c=open(UpdateRules.list(repo),"application/vnd.github+json");
            int code=c.getResponseCode();
            if (code==403 || code==429) throw new UpdateProblem(Why.BUSY,"HTTP "+code);
            if (code==404 || code>=300 && code<400) throw new UpdateProblem(Why.SOURCE,"HTTP "+code);
            if (code!=200) throw new UpdateProblem(Why.SERVER,"HTTP "+code);
            ByteArrayOutputStream out=new ByteArrayOutputStream();
            try (InputStream in=c.getInputStream()) {
                byte[] b=new byte[1<<14];
                for (int n; (n=in.read(b))>0;) { out.write(b,0,n); if (out.size()>MOST) throw new UpdateProblem(Why.LIST,"too long"); }
            }
            return out.toString("UTF-8");
        } catch (IOException e) { throw problem(e); }
        finally { if (c!=null) c.disconnect(); }
    }

    @Override public UpdateDownload.Answer get(String url,long from,String etag) throws UpdateProblem {
        try {
            HttpsURLConnection c=open(url,"application/octet-stream");
            c.setRequestProperty("Accept-Encoding","identity");
            if (from>0) { c.setRequestProperty("Range","bytes="+from+"-"); if (etag!=null) c.setRequestProperty("If-Range",etag); }
            int code;
            InputStream body;
            try { code=c.getResponseCode(); body=code<300 ? c.getInputStream() : null; }
            catch (IOException e) { c.disconnect(); throw e; }
            return new UpdateDownload.Answer() {
                @Override public int code() { return code; }
                @Override public String header(String name) { return c.getHeaderField(name); }
                @Override public int read(byte[] into) throws UpdateProblem {
                    try { return body==null ? -1 : body.read(into); } catch (IOException e) { throw problem(e); }
                }
                @Override public void close() { c.disconnect(); }
            };
        } catch (IOException e) { throw problem(e); }
    }

    /** Fails when there is no network, or one that may cost money and the player did not say "anyway". */
    static void network(Context context,boolean anyway) throws UpdateProblem {
        ConnectivityManager net=context.getSystemService(ConnectivityManager.class);
        if (net==null) return;
        if (net.getActiveNetwork()==null) throw new UpdateProblem(Why.OFFLINE,"no network");
        if (!anyway && net.isActiveNetworkMetered()) throw new UpdateProblem(Why.METERED,"");
    }
}
