import java.lang.reflect.Field;
import java.lang.reflect.Method;

/**
 * Diagnostic: call IInputManager.vibrate(deviceId, pattern, repeat, token) directly,
 * the same Binder call InputDevice.getVibrator().vibrate() makes on Android 9.
 * Uses reflection so it can be built without the Android SDK.
 *
 * Usage (via app_process): VibTest <deviceId> <durationMs>
 */
public class VibTest {
    public static void main(String[] args) throws Exception {
        int devId = Integer.parseInt(args[0]);
        long ms = Long.parseLong(args[1]);

        Class<?> imClass = Class.forName("android.hardware.input.InputManager");
        Object im = imClass.getMethod("getInstance").invoke(null);
        System.out.println("inputManager=" + im);

        Field mImField = imClass.getDeclaredField("mIm");
        mImField.setAccessible(true);
        Object iim = mImField.get(im);
        System.out.println("iim=" + iim + " class=" + iim.getClass().getName());

        Class<?> binder = Class.forName("android.os.Binder");
        Object token = binder.getDeclaredConstructor().newInstance();
        System.out.println("token=" + token);

        Method vibrate;
        try {
            vibrate = iim.getClass().getMethod("vibrate", int.class, long[].class, int.class,
                    Class.forName("android.os.IBinder"));
        } catch (NoSuchMethodException e) {
            vibrate = Class.forName("android.hardware.input.IInputManager").getMethod("vibrate",
                    int.class, long[].class, int.class, Class.forName("android.os.IBinder"));
        }
        System.out.println("vibrate(" + devId + ", [0," + ms + "], -1, token) ...");
        System.out.flush();
        vibrate.invoke(iim, devId, new long[] { 0L, ms }, -1, token);
        System.out.println("VIBRATE_CALL_RETURNED");
        System.out.flush();
        // Keep the JVM and token alive so the vibration is not canceled by token death.
        Thread.sleep(ms + 500);
        System.out.println("DONE");
    }
}
