package com.genymobile.scrcpy;

import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.res.Resources;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.drawable.AdaptiveIconDrawable;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.os.Looper;

import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Queries all launchable apps on the Android device via PackageManager inside app_process,
 * classifies Games vs Others, renders crisp 128x128 PNG icons, and emits a binary payload.
 */
public final class AppListExporter {
    private static final String[] KNOWN_GAME_PREFIXES = {
        "com.dts.freefire",
        "com.tencent.ig",
        "com.pubg.",
        "com.activision.callofduty",
        "com.mobile.legends",
        "com.miHoYo.",
        "com.HoYoverse.",
        "com.supercell.",
        "com.roblox.",
        "com.mojang.",
        "com.innersloth.",
        "com.gameloft.",
        "com.ea.game.",
        "com.ea.gp.",
        "com.miniclip.",
        "com.kiloo.",
        "com.sybo.",
        "com.epicgames.",
        "com.riotgames.",
        "com.garena.",
        "com.netease.",
        "com.ngame.",
        "com.king.",
        "com.nianticlabs.",
        "com.rockstargames.",
        "com.bandainamcoent.",
        "com.square_enix.",
        "com.kurogame.",
        "com.proxima.",
        "com.levelinfinite."
    };

    public static void main(String[] args) {
        try {
            if (Looper.getMainLooper() == null) {
                Looper.prepareMainLooper();
            }

            Context ctx = Server.getShellContext();
            if (ctx == null) {
                ctx = getSystemContext();
            }
            if (ctx == null) {
                System.err.println("Failed to obtain system context");
                System.exit(2);
            }

            PackageManager pm = ctx.getPackageManager();
            Intent intent = new Intent(Intent.ACTION_MAIN, null);
            intent.addCategory(Intent.CATEGORY_LAUNCHER);

            List<ResolveInfo> activities = null;
            try {
                activities = pm.queryIntentActivities(intent, 0);
            } catch (Throwable ignored) {
            }
            if (activities == null || activities.isEmpty()) {
                try {
                    Method qiau = pm.getClass().getMethod("queryIntentActivitiesAsUser", Intent.class, int.class, int.class);
                    @SuppressWarnings("unchecked")
                    List<ResolveInfo> alt = (List<ResolveInfo>) qiau.invoke(pm, intent, 0, 0);
                    if (alt != null) activities = alt;
                } catch (Throwable ignored) {
                }
            }
            if (activities == null) {
                activities = new ArrayList<>();
            }
            Set<String> seenPackages = new HashSet<>();

            class Entry {
                String pkg;
                String label;
                boolean isGame;
                byte[] png;
            }

            List<Entry> entries = new ArrayList<>();
            for (ResolveInfo ri : activities) {
                if (ri.activityInfo == null || ri.activityInfo.applicationInfo == null) continue;
                ApplicationInfo ai = ri.activityInfo.applicationInfo;
                String pkg = ai.packageName;
                if (pkg == null || seenPackages.contains(pkg)) continue;
                seenPackages.add(pkg);

                Entry e = new Entry();
                e.pkg = pkg;
                CharSequence lbl = ri.loadLabel(pm);
                e.label = lbl != null ? lbl.toString().replace('\n', ' ').trim() : pkg;
                if (e.label.isEmpty()) e.label = pkg;
                e.isGame = isGameApp(ai, pkg);
                e.png = renderIconPng(ri, pm, 128);
                entries.add(e);
            }

            Collections.sort(entries, (a, b) -> a.label.compareToIgnoreCase(b.label));

            DataOutputStream out = new DataOutputStream(System.out);
            out.writeBytes("APKS");
            out.writeInt(entries.size());
            for (Entry e : entries) {
                byte[] pkgBytes = e.pkg.getBytes(StandardCharsets.UTF_8);
                byte[] lblBytes = e.label.getBytes(StandardCharsets.UTF_8);
                out.writeShort(pkgBytes.length);
                out.write(pkgBytes);
                out.writeShort(lblBytes.length);
                out.write(lblBytes);
                out.writeByte(e.isGame ? 1 : 0);
                out.writeInt(e.png != null ? e.png.length : 0);
                if (e.png != null && e.png.length > 0) {
                    out.write(e.png);
                }
            }
            out.flush();
        } catch (Throwable t) {
            t.printStackTrace(System.err);
            System.exit(1);
        }
    }

    private static Context getSystemContext() {
        try {
            Class<?> atClass = Class.forName("android.app.ActivityThread");
            Method sysMain = atClass.getMethod("systemMain");
            Object at = sysMain.invoke(null);
            Method getSysCtx = atClass.getMethod("getSystemContext");
            return (Context) getSysCtx.invoke(at);
        } catch (Throwable t) {
            t.printStackTrace(System.err);
            return null;
        }
    }

    private static boolean isGameApp(ApplicationInfo ai, String pkg) {
        if ((ai.flags & ApplicationInfo.FLAG_IS_GAME) != 0) {
            return true;
        }
        if (Build.VERSION.SDK_INT >= 26 && ai.category == ApplicationInfo.CATEGORY_GAME) {
            return true;
        }
        for (String prefix : KNOWN_GAME_PREFIXES) {
            if (pkg.startsWith(prefix)) {
                return true;
            }
        }
        return false;
    }

    private static Drawable loadRawDrawable(ResolveInfo ri, PackageManager pm) {
        // First try loading directly from the app's own Resources at high density (480dpi)
        // to avoid OEM launcher wrapper drawables (e.g. EMUI HWDrawableWrapper) dropping foregrounds
        try {
            ApplicationInfo ai = ri.activityInfo.applicationInfo;
            int iconRes = ri.activityInfo.icon != 0 ? ri.activityInfo.icon : ai.icon;
            if (iconRes != 0) {
                Resources appRes = pm.getResourcesForApplication(ai);
                Drawable raw = appRes.getDrawableForDensity(iconRes, 480, null);
                if (raw != null) return raw;
            }
        } catch (Throwable ignored) {
        }
        Drawable d = ri.loadIcon(pm);
        if (d == null) d = ri.activityInfo.applicationInfo.loadIcon(pm);
        return d;
    }

    private static byte[] renderIconPng(ResolveInfo ri, PackageManager pm, int size) {
        try {
            Drawable d = loadRawDrawable(ri, pm);
            if (d == null) return new byte[0];

            Bitmap bmp = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
            Canvas canvas = new Canvas(bmp);

            Path clip = new Path();
            float r = size * 0.22f;
            clip.addRoundRect(new RectF(0, 0, size, size), r, r, Path.Direction.CW);
            canvas.clipPath(clip);

            if (Build.VERSION.SDK_INT >= 26 && d instanceof AdaptiveIconDrawable) {
                AdaptiveIconDrawable aid = (AdaptiveIconDrawable) d;
                // AdaptiveIconDrawable layers are 108dp with 72dp inner viewport -> expand bounds by 25% each side
                int pad = Math.round(size * 0.25f);
                Drawable bg = aid.getBackground();
                if (bg != null) {
                    bg.setBounds(-pad, -pad, size + pad, size + pad);
                    bg.draw(canvas);
                }
                Drawable fg = aid.getForeground();
                if (fg != null) {
                    fg.setBounds(-pad, -pad, size + pad, size + pad);
                    fg.draw(canvas);
                }
            } else if (d instanceof BitmapDrawable) {
                Bitmap src = ((BitmapDrawable) d).getBitmap();
                if (src != null) {
                    canvas.drawBitmap(src, null, new RectF(0, 0, size, size), null);
                } else {
                    d.setBounds(0, 0, size, size);
                    d.draw(canvas);
                }
            } else {
                d.setBounds(0, 0, size, size);
                d.draw(canvas);
            }

            ByteArrayOutputStream baos = new ByteArrayOutputStream();
            bmp.compress(Bitmap.CompressFormat.PNG, 92, baos);
            bmp.recycle();
            return baos.toByteArray();
        } catch (Throwable ignored) {
            return new byte[0];
        }
    }
}
