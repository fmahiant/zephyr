.. zephyr:code-sample:: hvac
   :name: HVAC Sample Application
   :relevant-api: adc_interface

   HVAC control application using ADC channels.

Overview
********

This sample demonstrates an HVAC (Heating, Ventilation, and Air Conditioning)
control application using the :ref:`ADC driver API <adc_api>`.

The sample reads ADC samples from configured channels and prints the readings
on the console. If voltage of the used reference can be obtained, the raw
readings are converted to millivolts.

Building and Running
********************

The sample is designed to work with the native_sim_zil board. To build and run:

.. code-block:: console

   west build -b native_sim_zil samples/zil/hvac
   west build -t run
