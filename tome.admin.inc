<?php
/**
 * @file
 * Administration form for Tome.
 */

module_load_include('inc', 'tome', 'includes/tome.generator');

/**
 * Builds the Tome administration form.
 */
function tome_admin_form($form, &$form_state) {
  $config = config('tome.settings');

  $form['output_directory'] = array(
    '#type' => 'textfield',
    '#title' => t('Output directory'),
    '#default_value' => $config->get('output_directory'),
    '#description' => t('A relative path is resolved from the Backdrop installation directory. Absolute paths are also accepted. The directory must be outside the Backdrop web root.'),
    '#required' => TRUE,
  );

  $form['actions'] = array('#type' => 'actions');
  $form['actions']['save'] = array(
    '#type' => 'submit',
    '#value' => t('Save settings'),
    '#submit' => array('tome_admin_form_save_submit'),
  );
  $form['actions']['generate'] = array(
    '#type' => 'submit',
    '#value' => t('Generate static site'),
    '#submit' => array('tome_admin_form_generate_submit'),
  );

  $form['help'] = array(
    '#type' => 'markup',
    '#markup' => '<p>' . t('The first version exports the front page and published nodes that can be fetched anonymously. It saves rendered HTML using the active Backdrop theme. Assets and internal links are not yet copied or rewritten.') . '</p>',
  );

  return $form;
}

/**
 * Validates the configured output directory.
 */
function tome_admin_form_validate($form, &$form_state) {
  $path = trim($form_state['values']['output_directory']);
  $result = tome_prepare_output_directory($path);
  if ($result === FALSE) {
    form_set_error('output_directory', t('The output directory could not be created, is not writable, or resolves inside the Backdrop web root.'));
  }
}

/**
 * Saves Tome settings.
 */
function tome_admin_form_save_submit($form, &$form_state) {
  config('tome.settings')
    ->set('output_directory', trim($form_state['values']['output_directory']))
    ->save();
  backdrop_set_message(t('Tome settings have been saved.'));
}

/**
 * Saves settings and generates the static site.
 */
function tome_admin_form_generate_submit($form, &$form_state) {
  $directory = trim($form_state['values']['output_directory']);
  config('tome.settings')->set('output_directory', $directory)->save();

  $result = tome_generate_site($directory);
  if ($result['success']) {
    backdrop_set_message(t('Tome generated @written page(s) in @directory. @failed page(s) could not be generated.', array(
      '@written' => $result['written'],
      '@directory' => $result['directory'],
      '@failed' => count($result['failures']),
    )));
  }
  else {
    backdrop_set_message(t('Tome could not generate the site: @message', array('@message' => $result['message'])), 'error');
  }

  if (!empty($result['failures'])) {
    foreach ($result['failures'] as $failure) {
      watchdog('tome', 'Could not generate @path: @reason', array(
        '@path' => $failure['path'],
        '@reason' => $failure['reason'],
      ), WATCHDOG_WARNING);
    }
    backdrop_set_message(t('Some pages could not be generated. See the Backdrop log for details.'), 'warning');
  }
}
