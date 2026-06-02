## What Changed in Communication with the Host

### 1. The Motion Command Format Has Not Changed

It is still:

timestamp,h1,h2,h3,h4,h5,h6

or, with a dynamic limit:

timestamp,h1,h2,h3,h4,h5,h6,dynamic_limit

where:

- `h1~h6`: height values, range `0~254`
- `-1`: ignore that motor
- `dynamic_limit`: now represents the adjacent height-value difference limit, no longer the angle difference limit

For example:

1716370000000,120,130,140,150,160,170,25

now means:

> The difference between adjacent height values must not exceed 25.

### 2. The `CFG` Configuration Format Has Not Changed, but the Meaning of `max_diff` Has

It is still:

CFG,max_diff,delay,min_pwm,timeout,report,motor_start_delay

The change is:

- Previously `max_diff` meant "maximum adjacent angle difference, in degrees"
- Now `max_diff` means "maximum adjacent height-value difference, as a 0~254 height value"

For example:

CFG,20,500,4500,6,1,800

now means:

> The default maximum adjacent height-value difference is 20.

### 3. The Error Return Text Has Changed

Previously, when the limit was exceeded, it returned something like:

{"motor":"DC", "status":"error", "msg":"Adjacent limit exceeded! Max diff is 20.0"}

Now it returns:

{"motor":"DC", "status":"error", "msg":"Adjacent height limit exceeded! Max height diff is 20.0"}

### 4. The Config-Update Return Field Names Have Not Changed, but Their Meaning Has

The firmware still returns:

{

  "motor": "DC",

  "status": "config_updated",

  "max_diff": 20.0,

  "delay": 500,

  "min_pwm": 4500,

  "timeout": 6,

  "report_rate": 1,

  "motor_start_delay": 800

}

The `max_diff` field name is unchanged, but it now represents a height-value difference, not an angle difference.
